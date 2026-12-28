#!/usr/bin/env python3
"""Real Chromium decodes simulated MJPEG video, directly and through the proxy.
Usage: python tools/video_browser_test.py [--chrome /path/to/chrome]
Loopback only: no robot, camera or controller is accessed.
"""
import argparse, asyncio, base64, contextlib, json, os, shutil, socket, subprocess, sys, tempfile, time
from pathlib import Path
from aiohttp import web, ClientSession
from mock_tank import diagnostic_snapshot
import tank_proxy as bridge

ROOT = Path(__file__).resolve().parents[1]
FPS = 10
# Solid 32x24 pictures; the tables are shared, only the scan differs.
_HEAD = ("/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAMCAgMCAgMDAwMEAwMEBQgFBQQEBQoHBwYIDAoMDAsKCwsNDhIQDQ4RDgsLEBYQERMU"
         "FRUVDA8XGBYUGBIUFRT/2wBDAQMEBAUEBQkFBQkUDQsNFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQU"
         "FBQUFBQUFBT/wAARCAAYACADASIAAhEBAxEB/8QAFQABAQAAAAAAAAAAAAAAAAAAA")
COLOURS = {
    "red": ((220, 30, 30), "Af/xAAUEAEAAAAAAAAAAAAAAAAAAAAA/8QAFgEBAQEAAAAAAAAAAAAAAAAAAAcI/8QAFBEBAAAAAAAAAAAAAAAA"
            "AAAAAP/aAAwDAQACEQMRAD8AiQCVN+gAAAAAP//Z"),
    "green": ((30, 200, 30), "AP/xAAUEAEAAAAAAAAAAAAAAAAAAAAA/8QAFQEBAQAAAAAAAAAAAAAAAAAAAAj/xAAUEQEAAAAAAAAAAAAAAA"
              "AAAAAA/9oADAMBAAIRAxEAPwCoCakhAAAAAAP/2Q=="),
    "blue": ((30, 30, 220), "Aj/xAAUEAEAAAAAAAAAAAAAAAAAAAAA/8QAFgEBAQEAAAAAAAAAAAAAAAAAAAYI/8QAFBEBAAAAAAAAAAAAAAA"
             "AAAAAAP/aAAwDAQACEQMRAD8AjQBv1LgAAAAAP//Z"),
}


def picture(colour):
    jpeg = base64.b64decode(_HEAD + COLOURS[colour][1])
    # A comment segment brings it to the size of a real VGA picture.
    return jpeg[:2] + b"\xff\xfe" + (20002).to_bytes(2, "big") + b"x" * 20000 + jpeg[2:]


class Device:
    """Synthetic ESP32: one web app on three ports, with a controllable stream."""
    def __init__(self):
        self.operator = bridge.Operator()
        self.colour = "red"
        self.mode = "live"  # live, broken (undecodable), frozen or cut (once, inside a picture)
        self.open = self.most_open = self.opened = self.sent = 0
        self.commands = []

    async def home(self, _):
        return web.FileResponse(ROOT / "deck/index.html")

    async def diag(self, request):
        with self.operator.http_permit(request):
            return web.json_response(diagnostic_snapshot())

    async def ws(self, request):
        lease = self.operator.claim(request.query.get("sid"))
        ws = web.WebSocketResponse()
        await ws.prepare(request)
        if lease is None:
            await ws.send_str("{session_busy}")
            await ws.close()
            return ws
        self.operator.activate(lease)
        try:
            await ws.send_str("{link_up}")
            async for message in ws:
                if message.data != "{Heartbeat}":
                    self.commands.append(json.loads(message.data))
        finally:
            self.operator.control_closed(lease)
        return ws

    async def stream(self, request):
        lease = self.operator.start_stream(request.query.get("sid"))
        response = web.StreamResponse(headers={"Content-Type": "multipart/x-mixed-replace;boundary=frame",
                                               "Access-Control-Allow-Origin": "*"})
        self.open += 1
        self.opened += 1
        self.most_open = max(self.most_open, self.open)
        try:
            await response.prepare(request)
            while self.operator.owns(lease) and request.transport and not request.transport.is_closing():
                await asyncio.sleep(1 / FPS)
                if self.mode == "frozen":
                    continue
                jpeg = picture(self.colour)
                if self.mode == "broken":
                    jpeg = jpeg[:2] + b"\0" * (len(jpeg) - 4) + jpeg[-2:]
                part = (b"\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n"
                        b"X-Frame-Sequence: %d\r\n\r\n" % (len(jpeg), self.sent + 1)) + jpeg
                if self.mode == "cut":
                    self.mode = "live"
                    await response.write(part[:9000])
                    request.transport.close()
                    break
                # Split inside the part header and inside the picture.
                for piece in (part[:50], part[50:7000], part[7000:]):
                    await response.write(piece)
                    await asyncio.sleep(.002)
                self.sent += 1
        except ConnectionError:
            pass
        finally:
            self.open -= 1
            self.operator.end_stream(lease)
        return response


def consecutive_sockets():
    for _ in range(30):
        with contextlib.ExitStack() as stack:
            first = stack.enter_context(socket.socket())
            first.bind(("127.0.0.1", 0))
            port, result = first.getsockname()[1], [first]
            try:
                for offset in (1, 2):
                    result.append(stack.enter_context(socket.socket()))
                    result[-1].bind(("127.0.0.1", port + offset))
            except (OSError, OverflowError):
                continue
            stack.pop_all()
            return port, result
    raise RuntimeError("Cannot reserve three consecutive loopback ports")


async def until(check, what, timeout=8):
    """Wait for the condition and return how long it took."""
    start = time.monotonic()
    while True:
        value = check()
        if asyncio.iscoroutine(value):
            value = await value
        if value:
            return time.monotonic() - start
        if time.monotonic() - start > timeout:
            raise AssertionError(f"not within {timeout} s: {what}")
        await asyncio.sleep(.03)


class Page:
    def __init__(self, ws):
        self.ws, self.seq, self.errors = ws, 0, []

    async def call(self, method, **params):
        self.seq += 1
        await self.ws.send_json({"id": self.seq, "method": method, "params": params})
        while True:
            message = await self.ws.receive_json(timeout=20)
            if message.get("method") == "Runtime.exceptionThrown":
                self.errors.append(message["params"]["exceptionDetails"])
            if message.get("id") == self.seq:
                if "error" in message:
                    raise RuntimeError(message["error"])
                return message["result"]

    async def ev(self, expression):
        result = await self.call("Runtime.evaluate", expression=expression, returnByValue=True, awaitPromise=True)
        if "exceptionDetails" in result:
            raise RuntimeError(result["exceptionDetails"])
        return result["result"].get("value")

    async def key(self, down):
        await self.call("Input.dispatchKeyEvent", type="keyDown" if down else "keyUp",
                        key="w", code="KeyW", windowsVirtualKeyCode=87)

    async def shows(self, colour):
        """Compare the centre of the picture that Chromium really decoded."""
        pixel = await self.ev("""(()=>{if(!feed.complete||!feed.naturalWidth)return null;
            const c=document.createElement('canvas');c.width=feed.naturalWidth;c.height=feed.naturalHeight;
            const g=c.getContext('2d');g.drawImage(feed,0,0);
            return [c.width,c.height,...g.getImageData(c.width/2,c.height/2,1,1).data]})()""")
        return bool(pixel) and pixel[:2] == [32, 24] and all(
            abs(a - b) < 12 for a, b in zip(pixel[2:5], COLOURS[colour][0]))


async def scenario(page, device, url, proxied):
    label = "proxy" if proxied else "direct"
    ev = page.ev
    fresh = lambda: ev("canPilot() && videoStatus.textContent==='VIDEO LIVE'")
    stopped = lambda since: any(c["N"] == 100 or (c["N"] == 122 and c["D1"] == c["D2"] == 0)
                                for c in device.commands[since:])
    driving = lambda since: any(c["N"] == 122 and c["D1"] > 0 for c in device.commands[since:])

    async def hold_forward():
        since = len(device.commands)
        await page.key(True)
        await until(lambda: driving(since), "drive command")

    async def show(colour):
        device.colour = colour
        return await until(lambda: page.shows(colour), f"{label}: {colour} picture")

    device.colour = "red"
    await page.call("Page.navigate", url=url)
    await page.call("Page.bringToFront")
    await until(lambda: ev("typeof canPilot==='function'"), "page")
    assert await ev("proxyMode") is proxied
    await until(fresh, "live video")
    await ev("""window.states=[];new MutationObserver(all=>all.forEach(m=>m.addedNodes.forEach(n=>states.push(n.data))))
             .observe(videoStatus,{childList:true})""")

    delays = [await show(c) for c in ("red", "green", "blue", "red")]
    assert max(delays) < 2, delays
    before, sent, start = await ev("vd.decoded"), device.sent, time.monotonic()
    await asyncio.sleep(2)
    decoded, sent, seconds = await ev("vd.decoded") - before, device.sent - sent, time.monotonic() - start
    # Generous for a busy CI machine; a stalled or skipping reader is far below.
    assert decoded >= sent * .6 and decoded >= seconds * FPS * .4, (decoded, sent, seconds)
    print(f"{label}: decoded {decoded} of {sent} pictures in {seconds:.1f} s, "
          f"new picture after at most {max(delays)*1000:.0f} ms", flush=True)

    errors = await ev("vd.errors")
    device.mode = "broken"
    await until(lambda: ev(f"vd.errors>={errors}+3"), "decode errors")
    device.mode = "live"
    await show("green")
    await until(fresh, "video after broken pictures")
    print(f"{label}: undecodable pictures counted and skipped", flush=True)

    await hold_forward()
    since = len(device.commands)
    device.mode = "frozen"
    waited = await until(lambda: ev("!canPilot()"), "stale video")
    # 4 s limit, checked every 0.5 s, counted from the last picture.
    assert 3.4 < waited < 6, waited
    await until(lambda: stopped(since), "stop after frozen video")
    await page.key(False)
    device.colour, device.mode = "blue", "live"
    await until(fresh, "video after freeze")
    await show("blue")
    assert await ev("states.includes('VIDEO STALE - STOPPED')")
    print(f"{label}: frozen video blocks driving after {waited:.1f} s and recovers", flush=True)

    await ev("states.length=0")
    await hold_forward()
    since, opened = len(device.commands), device.opened
    device.colour, device.mode = "red", "cut"
    waited = await until(lambda: page.shows("red"), "video after disconnect")
    await until(fresh, "video after disconnect")
    assert waited < 3.5, waited  # a retry, not the 4 s stale limit
    assert device.opened == opened + 1 and await ev("wsUp")
    # The proxy reopens the camera itself; the browser keeps its own stream.
    assert await ev("states.includes('VIDEO DISCONNECTED')") is not proxied
    if not proxied:
        await until(lambda: stopped(since), "stop after disconnect")
    await page.key(False)
    print(f"{label}: cut inside a picture, new one after {waited:.1f} s", flush=True)

    blob = await ev("feed.src")
    assert blob.startswith("blob:")
    await ev("disconnectSession()")
    await until(lambda: device.operator.current is None and not device.open, "device cleanup")
    assert device.most_open == 1, device.most_open
    assert await ev("imageUrl===null && videoAbort===null && !feed.hasAttribute('src')")
    assert await ev(f"fetch({json.dumps(blob)}).then(()=>false,()=>true)"), "picture memory not released"
    opened = device.opened
    await asyncio.sleep(1.5)  # longer than the 1.2 s retry
    assert device.opened == opened, "video reopened after an explicit disconnect"
    print(f"{label}: one stream at a time, everything released on disconnect", flush=True)


async def main(chrome):
    device = Device()
    app = web.Application()
    app.add_routes([web.get("/", device.home), web.get("/stream", device.stream),
                    web.get("/video-diag", device.diag), web.get("/ws", device.ws)])
    operator = bridge.Operator()
    proxy = web.Application()
    proxy[bridge.OPERATOR] = operator
    proxy.add_routes([web.get("/", bridge.index), web.get("/stream", bridge.stream),
                      web.get("/video-diag", bridge.video_diag), web.get("/ws", bridge.ws)])
    runners = [web.AppRunner(a, access_log=None, shutdown_timeout=.1) for a in (app, proxy)]
    browser = None
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
        try:
            for runner in runners:
                await runner.setup()
            port, sockets = consecutive_sockets()
            for sock in sockets:
                await web.SockSite(runners[0], sock).start()
            bridge.TANK, bridge.TOKEN = "127.0.0.1", "synthetic-key"
            bridge.WEB_PORT, bridge.STREAM_PORT, bridge.WS_PORT = port, port + 1, port + 2
            await web.TCPSite(runners[1], "127.0.0.1", 0).start()
            proxy_port = runners[1].addresses[0][1]
            browser = subprocess.Popen([
                chrome, "--headless", "--no-sandbox", "--disable-dev-shm-usage", "--disable-background-networking",
                "--disable-component-update", "--no-first-run", "--disable-sync", "--remote-debugging-address=127.0.0.1",
                "--remote-debugging-port=0", "--user-data-dir=" + profile, "--window-size=1280,800", "about:blank"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ready = Path(profile, "DevToolsActivePort")
            await until(lambda: ready.exists() and ready.read_text().count("\n"), "Chromium start", 30)
            debug = ready.read_text().split()[0]
            async with ClientSession() as client:
                async with client.get(f"http://127.0.0.1:{debug}/json/list") as r:
                    tab = next(t for t in await r.json() if t["type"] == "page")
                async with client.ws_connect(tab["webSocketDebuggerUrl"], max_msg_size=0) as ws:
                    page = Page(ws)
                    await page.call("Runtime.enable")
                    await page.call("Page.enable")
                    await scenario(page, device, f"http://127.0.0.1:{port}/?diag=1", False)
                    await scenario(page, device, f"http://127.0.0.1:{proxy_port}/?proxy=1&diag=1", True)
                    await until(lambda: operator.current is None, "proxy cleanup")
                    assert not page.errors, page.errors[:1]
        finally:
            if browser:
                browser.terminate()
                browser.wait(timeout=10)
            for runner in reversed(runners):
                await runner.cleanup()
    print("Browser video test passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--chrome", default=os.environ.get("CHROME") or next(
        filter(None, map(shutil.which, ("google-chrome", "chromium", "chromium-browser"))), None),
        help="Chromium or headless shell executable (default: $CHROME or the installed one)")
    args = parser.parse_args()
    if not args.chrome:
        sys.exit("Chromium not found: pass --chrome PATH")
    asyncio.run(main(args.chrome))
