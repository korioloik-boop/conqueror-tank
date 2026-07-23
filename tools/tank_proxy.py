#!/usr/bin/env python3
"""Reverse proxy on the host for remote tank access, with MULTIPLEXING.

Serves the cockpit and forwards the tank's video/websocket/http to it, injecting
the tank access token server-side so it never rides in the browser. Meant to be
exposed to the tailnet via `tailscale serve`.

Multiplexing is the point: the proxy holds exactly ONE upstream MJPEG stream and
ONE upstream WebSocket to the camera, and fans them out to any number of
browsers/devices. So no matter how many people watch, the ESP32-S3 only ever
sees a single client, which is what its tiny socket + WiFi budget can handle.
That kills the "second viewer freezes everything" problem.

Env:
  TANK_HOST         tank hostname (default conqueror.local)
  TANK_TOKEN        tank access token (required)
  PROXY_PORT        local listen port (default 8790)
  TANK_WEB_PORT / TANK_STREAM_PORT / TANK_WS_PORT  upstream ports (80/81/82)
  SNAP_DIR          snapshot folder (default ~/conqueror-snaps)
"""
import asyncio
import datetime
import html
import os
import re
import socket
from urllib.parse import quote

import aiohttp
from aiohttp import web

TANK = os.environ.get("TANK_HOST", "conqueror.local")
PORT = int(os.environ.get("PROXY_PORT", "8790"))
WEB_PORT = int(os.environ.get("TANK_WEB_PORT", "80"))
STREAM_PORT = int(os.environ.get("TANK_STREAM_PORT", "81"))
WS_PORT = int(os.environ.get("TANK_WS_PORT", "82"))
HERE = os.path.dirname(__file__)
DECK = os.path.join(HERE, "..", "deck", "index.html")
SNAP_DIR = os.path.expanduser(os.environ.get("SNAP_DIR", "~/conqueror-snaps"))


def _token():
    tok = os.environ.get("TANK_TOKEN", "")
    if tok:
        return tok
    try:
        with open(os.path.join(HERE, "..", "esp32-cam-sta", "secrets.h")) as f:
            for line in f:
                if "ACCESS_TOKEN" in line and '"' in line:
                    return line.split('"')[1]
    except OSError:
        pass
    return ""


TOKEN = _token()

# Resolve the tank's mDNS name to an IP once and cache it, so rapid reconnects
# don't hammer/flake on mDNS (which threw "Name or service not known" under load).
# Cleared on any upstream error so a rebooted tank with a new DHCP lease is picked
# up on the next attempt.
_ip = {"v": None}


def _host():
    if _ip["v"]:
        return _ip["v"]
    try:
        _ip["v"] = socket.gethostbyname(TANK)
    except OSError:
        return TANK
    return _ip["v"]


def _reresolve():
    _ip["v"] = None


def _safe(s):
    # Never let the access token reach a log line (aiohttp errors quote the URL).
    s = str(s)
    return s.replace(TOKEN, "***") if TOKEN else s


def _web():
    return f"http://{_host()}:{WEB_PORT}"


def _stream_url():
    return f"http://{_host()}:{STREAM_PORT}/stream?k={TOKEN}"


def _ws_url():
    return f"ws://{_host()}:{WS_PORT}/ws?k={TOKEN}"


# ---- MJPEG stream multiplexer ---------------------------------------------

async def _iter_mjpeg(reader):
    """Yield raw JPEG frames from a multipart/x-mixed-replace stream reader."""
    buf = b""
    while True:
        while b"\r\n\r\n" not in buf:
            chunk = await reader.read(8192)
            if not chunk:
                return
            buf += chunk
        head, buf = buf.split(b"\r\n\r\n", 1)
        m = re.search(rb"Content-Length:\s*(\d+)", head)
        if not m:
            continue  # resync on a malformed part header
        n = int(m.group(1))
        while len(buf) < n:
            chunk = await reader.read(8192)
            if not chunk:
                return
            buf += chunk
        yield buf[:n]
        buf = buf[n:]


class StreamHub:
    """One upstream MJPEG connection to the tank, fanned out to many clients.

    Each client gets its own small queue; a slow client drops old frames (never
    back-pressures the shared upstream). The upstream runs only while >=1 client
    is connected, and retries on error.
    """

    def __init__(self):
        self.clients = set()   # set[asyncio.Queue]
        self.task = None
        self.latest = None

    def _ensure(self):
        if self.task is None or self.task.done():
            self.task = asyncio.create_task(self._run())

    async def _run(self):
        # sock_read: if the upstream stalls (frames stop but the socket stays
        # open, e.g. a WiFi brownout) for this long, the read times out and we
        # reconnect, instead of hanging forever waiting for frames that never come.
        timeout = aiohttp.ClientTimeout(total=None, sock_read=8, sock_connect=10)
        while self.clients:
            try:
                async with aiohttp.ClientSession(timeout=timeout) as s:
                    async with s.get(_stream_url()) as r:
                        async for frame in _iter_mjpeg(r.content):
                            self.latest = frame
                            for q in list(self.clients):
                                if q.full():
                                    try:
                                        q.get_nowait()
                                    except asyncio.QueueEmpty:
                                        pass
                                try:
                                    q.put_nowait(frame)
                                except asyncio.QueueFull:
                                    pass
                            if not self.clients:
                                break
            except Exception as e:
                print("stream hub:", _safe(e))
                _reresolve()
            if self.clients:
                await asyncio.sleep(1)
        self.task = None
        self.latest = None

    async def subscribe(self):
        q = asyncio.Queue(maxsize=2)
        self.clients.add(q)
        self._ensure()
        return q

    def unsubscribe(self, q):
        self.clients.discard(q)


async def _write_frame(resp, frame):
    await resp.write(b"\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n"
                     % len(frame))
    await resp.write(frame)


async def stream(request):
    hub = request.app["streamhub"]
    q = await hub.subscribe()
    resp = web.StreamResponse(status=200, headers={
        "Content-Type": "multipart/x-mixed-replace;boundary=frame",
        "Cache-Control": "no-cache",
    })
    await resp.prepare(request)
    try:
        if hub.latest is not None:      # show video immediately, before the next frame
            await _write_frame(resp, hub.latest)
        while True:
            await _write_frame(resp, await q.get())
    except (ConnectionResetError, ConnectionError, asyncio.CancelledError):
        pass
    finally:
        hub.unsubscribe(q)
    return resp


# ---- WebSocket multiplexer -------------------------------------------------

class WsHub:
    """One upstream WS to the tank; broadcast tank->clients, forward clients->tank.

    Keeps the upstream alive while >=1 client is connected (with a 1 Hz heartbeat
    so the camera dead-man does not fire). On ANY client disconnect it sends a
    stop to the tank: with a single shared upstream the camera can't see an
    individual browser drop, so a driver whose tab crashes mid-drive would
    otherwise keep rolling. Stopping on disconnect is the safe choice (a watcher
    leaving briefly stops motion; the next drive command resumes it).
    """

    def __init__(self):
        self.clients = set()   # set[web.WebSocketResponse]
        self.up = None
        self.task = None

    def _ensure(self):
        if self.task is None or self.task.done():
            self.task = asyncio.create_task(self._run())

    async def _run(self):
        while self.clients:
            session = aiohttp.ClientSession()
            hb = None
            try:
                async with session.ws_connect(_ws_url()) as up:
                    self.up = up
                    hb = asyncio.create_task(self._heartbeat(up))
                    async for msg in up:
                        if msg.type == aiohttp.WSMsgType.TEXT:
                            for c in list(self.clients):
                                try:
                                    await c.send_str(msg.data)
                                except Exception:
                                    pass
                        elif msg.type in (aiohttp.WSMsgType.CLOSED, aiohttp.WSMsgType.ERROR):
                            break
            except Exception as e:
                print("ws hub:", _safe(e))
                _reresolve()
            finally:
                self.up = None
                if hb:
                    hb.cancel()
                await session.close()
            if self.clients:
                await asyncio.sleep(1)
        self.task = None

    async def _heartbeat(self, up):
        try:
            while True:
                await asyncio.sleep(1)
                await up.send_str("{Heartbeat}")
        except asyncio.CancelledError:
            pass
        except Exception:
            pass

    async def send(self, data):
        up = self.up
        if up is not None and not up.closed:
            try:
                await up.send_str(data)
            except Exception:
                pass

    def subscribe(self, ws):
        self.clients.add(ws)
        self._ensure()

    async def unsubscribe(self, ws):
        self.clients.discard(ws)
        await self.send('{"H":"t","N":100}')  # safety stop on any client drop


async def ws(request):
    hub = request.app["wshub"]
    client = web.WebSocketResponse()
    await client.prepare(request)
    hub.subscribe(client)
    # Let the shared upstream come up (it connects lazily on first subscribe) so
    # an early command isn't dropped by hub.send() before self.up exists.
    for _ in range(30):
        if hub.up is not None:
            break
        await asyncio.sleep(0.1)
    try:
        async for msg in client:
            if msg.type == aiohttp.WSMsgType.TEXT:
                await hub.send(msg.data)
    finally:
        await hub.unsubscribe(client)
    return client


# ---- One-shot HTTP + snapshots (unchanged behavior) ------------------------

async def index(request):
    if "proxy" not in request.query:
        raise web.HTTPFound("/?proxy=1")
    return web.FileResponse(DECK)


async def capture(request):
    async with aiohttp.ClientSession() as s:
        async with s.get(f"{_web()}/capture?k={TOKEN}") as r:
            body = await r.read()
            return web.Response(body=body, status=r.status,
                                content_type=r.headers.get("Content-Type", "image/jpeg"))


async def control(request):
    extra = "".join(f"&{k}={v}" for k, v in request.query.items() if k != "k")
    async with aiohttp.ClientSession() as s:
        async with s.get(f"{_web()}/control?k={TOKEN}{extra}") as r:
            return web.Response(body=await r.read(), status=r.status,
                                content_type=r.headers.get("Content-Type", "text/plain"))


def _shots():
    os.makedirs(SNAP_DIR, exist_ok=True)
    return sorted((x for x in os.listdir(SNAP_DIR) if x.endswith(".jpg")), reverse=True)


async def snap(request):
    async with aiohttp.ClientSession() as s:
        async with s.get(f"{_web()}/capture?k={TOKEN}") as r:
            img = await r.read()
    os.makedirs(SNAP_DIR, exist_ok=True)
    name = "snap-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")[:-3] + ".jpg"
    with open(os.path.join(SNAP_DIR, name), "wb") as f:
        f.write(img)
    return web.json_response({"ok": True, "file": name, "count": len(_shots())})


async def snaps(request):
    shots = _shots()
    cards = "\n".join(
        f'<a class="s" href="/snaps/{quote(n)}" target="_blank" rel="noopener">'
        f'<img loading="lazy" src="/snaps/{quote(n)}" alt="{html.escape(n)}">'
        f'<span>{html.escape(n[5:-4])}</span></a>'
        for n in shots
    )
    empty = "" if shots else '<p class="e">No snapshots yet. Press SNAPSHOT or the X button.</p>'
    page = f"""<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>CONQUEROR SHOTS</title>
<style>
:root {{ --bg:#14161a; --panel:#1d2127; --line:#343b45; --ink:#d7dde6; --dim:#79838f; --accent:#4aa3c7; }}
* {{ box-sizing:border-box; margin:0; }}
body {{ background:var(--bg); color:var(--ink); font:14px/1.45 "IBM Plex Mono",ui-monospace,Menlo,monospace; padding:16px; }}
h1 {{ font-size:12px; letter-spacing:.14em; color:var(--dim); text-transform:uppercase; margin-bottom:14px; }}
h1 b {{ color:var(--accent); font-weight:400; }}
.g {{ display:grid; gap:10px; grid-template-columns:repeat(auto-fill,minmax(180px,1fr)); }}
.s {{ display:block; border:1px solid var(--line); border-radius:6px; overflow:hidden; background:var(--panel); text-decoration:none; }}
.s img {{ width:100%; height:135px; object-fit:cover; display:block; background:#000; }}
.s span {{ display:block; padding:6px 8px; font-size:11px; color:var(--dim); }}
.e {{ color:var(--dim); }}
</style></head><body>
<h1>Conqueror <b>snapshots</b> // {len(shots)} saved</h1>
<div class="g">{cards}</div>{empty}
</body></html>"""
    return web.Response(text=page, content_type="text/html")


async def snapfile(request):
    name = os.path.basename(request.match_info["name"])
    fp = os.path.join(SNAP_DIR, name)
    if not name.endswith(".jpg") or not os.path.isfile(fp):
        raise web.HTTPNotFound()
    return web.FileResponse(fp)


def main():
    if not TOKEN:
        raise SystemExit("TANK_TOKEN is required")
    app = web.Application()
    app["streamhub"] = StreamHub()
    app["wshub"] = WsHub()
    app.router.add_get("/", index)
    app.router.add_get("/stream", stream)
    app.router.add_get("/ws", ws)
    app.router.add_get("/capture", capture)
    app.router.add_get("/control", control)
    app.router.add_get("/snap", snap)
    app.router.add_get("/snaps", snaps)
    app.router.add_get("/snaps/{name}", snapfile)
    print(f"tank proxy (multiplexed): http://127.0.0.1:{PORT}  ->  tank {TANK}")
    web.run_app(app, host="127.0.0.1", port=PORT, print=None)


if __name__ == "__main__":
    main()
