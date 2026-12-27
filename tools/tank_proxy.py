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
import json
import time
import os
import re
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

# aiohttp's asynchronous resolver handles hostnames without blocking the
# event loop (the pilot lease must not depend on synchronous mDNS).
def _host():
    return TANK

def _reresolve():
    pass  # sessions are recreated on reconnect, so DNS is resolved again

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

MAX_HEADER = 4096
MAX_FRAME = 2 * 1024 * 1024

async def _iter_mjpeg(reader):
    """Bounded reader of Content-Length MJPEG parts. Corruption forces reconnect."""
    buf = bytearray()
    while True:
        while b"\r\n\r\n" not in buf:
            if len(buf) > MAX_HEADER:
                raise ValueError("MJPEG header too large")
            chunk = await reader.read(8192)
            if not chunk:
                return
            buf.extend(chunk)
        i = buf.index(b"\r\n\r\n")
        if i > MAX_HEADER:
            raise ValueError("MJPEG header too large")
        head = bytes(buf[:i])
        del buf[:i+4]
        m = re.search(rb"(?im)^Content-Length:\s*(\d+)\s*$", head)
        if not m:
            raise ValueError("missing MJPEG frame length")
        n = int(m.group(1))
        if not 0 < n <= MAX_FRAME:
            raise ValueError("invalid MJPEG frame length")
        while len(buf) < n:
            chunk = await reader.read(8192)
            if not chunk:
                return
            buf.extend(chunk)
        frame = bytes(buf[:n])
        del buf[:n]
        if not (frame.startswith(b"\xff\xd8") and frame.endswith(b"\xff\xd9")):
            raise ValueError("invalid JPEG markers")
        yield frame


class StreamHub:
    """One upstream, bounded latest-frame queues, explicit client lifecycle."""
    def __init__(self):
        self.clients = set()
        self.task = None
        self.latest = None

    def _ensure(self):
        if self.task is None or self.task.done():
            self.task = asyncio.create_task(self._run())
            self.task.add_done_callback(self._done)

    def _done(self, task):
        if self.task is task:
            self.task = None
            self.latest = None
            if self.clients:
                self._ensure()

    async def _run(self):
        timeout = aiohttp.ClientTimeout(total=None, sock_read=6, sock_connect=5)
        while self.clients:
            try:
                async with aiohttp.ClientSession(timeout=timeout) as s:
                    async with s.get(_stream_url()) as r:
                        r.raise_for_status()
                        if not r.headers.get("Content-Type", "").lower().startswith("multipart/x-mixed-replace"):
                            raise ValueError("upstream is not MJPEG")
                        frames = _iter_mjpeg(r.content)
                        while self.clients:
                            try:
                                frame = await asyncio.wait_for(anext(frames), timeout=6)
                            except StopAsyncIteration:
                                break
                            self.latest = frame
                            for q in list(self.clients):
                                if q.full():
                                    q.get_nowait()
                                q.put_nowait(frame)
            except asyncio.CancelledError:
                raise
            except Exception as e:
                print("stream hub:", _safe(e))
            finally:
                self.latest = None
                _reresolve()
                for q in self.clients:
                    while not q.empty():
                        q.get_nowait()
            if self.clients:
                await asyncio.sleep(0.5)

    async def subscribe(self):
        q = asyncio.Queue(maxsize=1)
        self.clients.add(q)
        self._ensure()
        return q

    def unsubscribe(self, q):
        self.clients.discard(q)
        if not self.clients and self.task:
            self.task.cancel()

async def _write_frame(resp, frame):
    await resp.write(b"\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n" % len(frame))
    await resp.write(frame)

async def stream(request):
    hub = request.app["streamhub"]
    q = await hub.subscribe()
    resp = web.StreamResponse(status=200, headers={
        "Content-Type": "multipart/x-mixed-replace;boundary=frame",
        "Cache-Control": "no-store",
    })
    try:
        await resp.prepare(request)
        if hub.latest is not None:
            await asyncio.wait_for(_write_frame(resp, hub.latest), 2)
        while True:
            frame = await asyncio.wait_for(q.get(), timeout=7)
            await asyncio.wait_for(_write_frame(resp, frame), timeout=2)
    except (ConnectionError, asyncio.TimeoutError):
        resp.force_close()
    finally:
        hub.unsubscribe(q)
    return resp


# ---- WebSocket multiplexer -------------------------------------------------
MOTION = {1, 2, 3, 4, 101, 102, 120}
STOP = '{"H":"t","N":100}'
PILOT_TTL = 1.5

def _command(data):
    if len(data.encode("utf-8")) > 95:
        return None
    try:
        obj = json.loads(data)
        return obj if isinstance(obj, dict) and type(obj.get("N")) is int else None
    except (ValueError, TypeError):
        return None

def _motion_stop(obj):
    n = obj["N"]
    return (n == 102 and obj.get("D1") == 9) or (n == 120 and
        (obj.get("D1") == 0 or obj.get("D2") == 0) and
        (obj.get("D3") == 0 or obj.get("D4") == 0))

class WsHub:
    """One upstream WS; only an active pilot may refresh the motion lease."""
    def __init__(self):
        self.clients = set()
        self.up = None
        self.task = None
        self.pilot = None
        self.pilot_at = 0.0
        self.lock = asyncio.Lock()

    def _ensure(self):
        if self.task is None or self.task.done():
            self.task = asyncio.create_task(self._run())
            self.task.add_done_callback(self._done)

    def _done(self, task):
        if self.task is task:
            self.task = None
            self.up = None
            self.pilot = None
            if self.clients:
                self._ensure()

    async def _notify(self, client, data):
        try:
            await asyncio.wait_for(client.send_str(data), 0.35)
        except (ConnectionError, RuntimeError, asyncio.TimeoutError):
            try:
                await asyncio.wait_for(client.close(), 0.5)
            except Exception:
                pass

    async def _broadcast(self, data):
        await asyncio.gather(*(self._notify(c, data) for c in list(self.clients)))

    async def _run(self):
        timeout = aiohttp.ClientTimeout(total=None, sock_connect=5)
        while self.clients:
            tick = None
            try:
                async with aiohttp.ClientSession(timeout=timeout) as session:
                    async with session.ws_connect(_ws_url(), heartbeat=10, max_msg_size=1024) as up:
                        # Reconnect never replays old moves or retains an old owner.
                        self.pilot = None
                        self.up = up
                        await self._broadcast("{link_up}")
                        tick = asyncio.create_task(self._tick(up))
                        try:
                            async for msg in up:
                                if msg.type == aiohttp.WSMsgType.TEXT:
                                    await self._broadcast(msg.data)
                        finally:
                            tick.cancel()
                            await asyncio.gather(tick, return_exceptions=True)
            except asyncio.CancelledError:
                raise
            except Exception as e:
                print("ws hub:", _safe(e))
            finally:
                self.up = None
                self.pilot = None
                _reresolve()
                await self._broadcast("{link_down}")
            if self.clients:
                await asyncio.sleep(0.5)

    async def _send_locked(self, data):
        up = self.up
        if up is None or up.closed:
            return False
        try:
            await asyncio.wait_for(up.send_str(data), 0.5)
            return True
        except (ConnectionError, RuntimeError, asyncio.TimeoutError):
            await up.close()
            return False

    async def _tick(self, up):
        next_poll = next_heartbeat = 0.0
        while self.clients and not up.closed:
            async with self.lock:
                now = time.monotonic()
                if self.pilot is not None and now - self.pilot_at >= PILOT_TTL:
                    self.pilot = None
                    await self._send_locked(STOP)
                # Network heartbeat is not a drive keepalive. One range request
                # every 700 ms for the whole cockpit, irrespective of viewers.
                if now >= next_heartbeat:
                    if not await self._send_locked("{Heartbeat}"):
                        return
                    next_heartbeat = now + 1
                if now >= next_poll:
                    if not await self._send_locked('{"H":"d","N":21,"D1":2}'):
                        return
                    next_poll = now + 0.7
            await asyncio.sleep(0.1)

    async def send(self, client, data):
        if data == "{Heartbeat}":
            return True
        obj = _command(data)
        if obj is None:
            return False
        n = obj["N"]
        # The deck uses a single central range poll. Explicit CLI-style
        # requests with a different tag still get forwarded.
        if n == 21 and obj.get("H") == "d":
            return True
        async with self.lock:
            now = time.monotonic()
            if self.pilot is not None and now - self.pilot_at >= PILOT_TTL:
                self.pilot = None
                await self._send_locked(STOP)
            if n == 100:
                self.pilot = None
                return await self._send_locked(data)
            if n == 121:
                if self.pilot is not client:
                    return False
                ok = await self._send_locked(data)
                if ok:
                    self.pilot_at = now
                return ok
            if n in MOTION:
                if _motion_stop(obj):
                    if self.pilot is None:
                        return True
                    if self.pilot is not client:
                        return False
                    self.pilot = None
                    return await self._send_locked(STOP)
                if self.pilot is not None and self.pilot is not client:
                    return False
                ok = await self._send_locked(data)
                if ok:
                    self.pilot, self.pilot_at = client, now
                return ok
            if n not in (21, 22, 23) and self.pilot is not None and self.pilot is not client:
                return False
            return await self._send_locked(data)

    def subscribe(self, ws):
        self.clients.add(ws)
        self._ensure()

    async def unsubscribe(self, ws):
        self.clients.discard(ws)
        async with self.lock:
            if self.pilot is ws:
                self.pilot = None
                await self._send_locked(STOP)
            if not self.clients and self.task:
                self.task.cancel()

async def ws(request):
    hub = request.app["wshub"]
    client = web.WebSocketResponse(heartbeat=10, max_msg_size=1024)
    await client.prepare(request)
    hub.subscribe(client)
    try:
        if hub.up is not None:
            await hub._notify(client, "{link_up}")
        async for msg in client:
            if msg.type == aiohttp.WSMsgType.TEXT:
                if not await hub.send(client, msg.data):
                    await hub._notify(client, "{pilot_busy}")
    finally:
        await hub.unsubscribe(client)
    return client


# ---- One-shot HTTP + snapshots (unchanged behavior) ------------------------

async def index(request):
    if "proxy" not in request.query:
        raise web.HTTPFound("/?proxy=1" + "".join("&"+name+"=1" for name in ("diag", "gpdebug") if request.query.get(name) == "1"))
    return web.FileResponse(DECK)


async def video_diag(request):
    try:
        async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=3)) as s:
            async with s.get(f"{_web()}/video-diag", params={"k": TOKEN}, allow_redirects=False) as r:
                if r.status != 200 or r.content_type != "application/json":
                    return web.json_response({"error": "diagnostics unavailable"}, status=502)
                try:
                    await r.content.readexactly(8193)
                except asyncio.IncompleteReadError as e:
                    body = e.partial
                else:
                    return web.json_response({"error": "diagnostics too large"}, status=502)
        return web.Response(body=body, content_type="application/json",
                            headers={"Cache-Control": "no-store"})
    except (aiohttp.ClientError, asyncio.TimeoutError):
        return web.json_response({"error": "diagnostics unavailable"}, status=502)


async def capture(request):
    async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=5)) as s:
        async with s.get(f"{_web()}/capture", params={"k": TOKEN}) as r:
            body = await r.read()
            return web.Response(body=body, status=r.status,
                                content_type=r.headers.get("Content-Type", "image/jpeg"))


async def control(request):
    extra = {key: value for key, value in request.query.items() if key != "k"}
    extra["k"] = TOKEN
    async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=5)) as s:
        async with s.get(f"{_web()}/control", params=extra) as r:
            return web.Response(body=await r.read(), status=r.status,
                                content_type=r.headers.get("Content-Type", "text/plain"))


def _shots():
    os.makedirs(SNAP_DIR, exist_ok=True)
    return sorted((x for x in os.listdir(SNAP_DIR) if x.endswith(".jpg")), reverse=True)


async def snap(request):
    img = request.app["streamhub"].latest
    if img is None:
        async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=5)) as s:
            async with s.get(f"{_web()}/capture", params={"k": TOKEN}) as r:
                if r.status != 200 or not r.headers.get("Content-Type", "").startswith("image/jpeg"):
                    raise web.HTTPServiceUnavailable(text="camera unavailable")
                img = await r.read()
    if not (img.startswith(b"\xff\xd8") and img.endswith(b"\xff\xd9")):
        raise web.HTTPBadGateway(text="invalid JPEG")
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
    app.router.add_get("/video-diag", video_diag)
    app.router.add_get("/control", control)
    app.router.add_get("/snap", snap)
    app.router.add_get("/snaps", snaps)
    app.router.add_get("/snaps/{name}", snapfile)
    print(f"tank proxy (multiplexed): http://127.0.0.1:{PORT}  ->  tank {TANK}")
    web.run_app(app, host="127.0.0.1", port=PORT, print=None)


if __name__ == "__main__":
    main()
