#!/usr/bin/env python3
"""Local, single-operator cockpit bridge. Tailscale may expose the loopback
host over HTTPS (Gamepad API / browser secure context). The LAN front door
authenticates separately. One random document SID is forwarded to the ESP
across one WS, one bounded MJPEG stream and short HTTP requests.
"""
import asyncio
from contextlib import contextmanager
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

def _web():
    return f"http://{TANK}:{WEB_PORT}"


def _stream_url():
    return f"http://{TANK}:{STREAM_PORT}/stream"


def _ws_url():
    return f"ws://{TANK}:{WS_PORT}/ws"


def upstream_params(lease):
    return {"k": TOKEN, "sid": lease.sid}


def valid_sid(sid):
    return bool(re.fullmatch(r"[a-f0-9]{32}", sid or ""))


class Lease:
    def __init__(self, sid):
        self.sid = sid
        self.active = False
        self.control_closed = False
        self.closing = asyncio.Event()
        self.streaming = False
        self.http = 0
        self.latest = None


class Operator:
    """All state transitions are synchronous on one asyncio event loop.
    No queued takeover: keep the lease reserved until its operations drain."""
    def __init__(self):
        self.current = None

    def claim(self, sid):
        if not valid_sid(sid) or self.current is not None:
            return None
        self.current = Lease(sid)
        return self.current

    def owns(self, lease):
        return self.current is lease and lease.active and not lease.closing.is_set()

    def authorize(self, sid):
        current = self.current
        if current and self.owns(current) and current.sid == sid:
            return current
        raise web.HTTPConflict(text="Active cockpit session required or another operator is connected")

    def activate(self, lease):
        if self.current is lease and not lease.closing.is_set():
            lease.active = True

    def begin_close(self, lease):
        if self.current is lease:
            lease.active = False
            lease.closing.set()
            lease.latest = None

    def _drain(self, lease):
        if self.current is lease and lease.control_closed and not lease.streaming and not lease.http:
            self.current = None

    def control_closed(self, lease):
        self.begin_close(lease)
        lease.control_closed = True
        self._drain(lease)

    def start_stream(self, sid):
        lease = self.authorize(sid)
        if lease.streaming:
            raise web.HTTPConflict(text="This cockpit already has a video connection")
        lease.streaming = True
        return lease

    def end_stream(self, lease):
        lease.streaming = False
        lease.latest = None
        self._drain(lease)

    @contextmanager
    def http_permit(self, request):
        lease = self.authorize(request.query.get("sid"))
        lease.http += 1
        try:
            yield lease
        finally:
            lease.http -= 1
            self._drain(lease)


OPERATOR = web.AppKey("operator", Operator)

# ---- Single MJPEG reader / bounded latest-frame queue ----------------------
MAX_HEADER = 4096
MAX_FRAME = 2 * 1024 * 1024

async def _iter_mjpeg(reader):
    """Bounded reader of Content-Length MJPEG parts. Corruption forces reconnect.
    Yields each JPEG with the camera's X-Frame-Sequence, or None without one."""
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
        seq = re.search(rb"(?im)^X-Frame-Sequence:\s*(\d{1,10})\s*$", head)
        yield frame, int(seq.group(1)) if seq else None


async def _read_video(operator, lease, queue):
    # Retain the bounded MJPEG parser and one-slot latest-frame buffer; don't
    # create per-viewer queues, don't open a camera stream without a control WS.
    timeout = aiohttp.ClientTimeout(total=None, sock_read=6, sock_connect=5)
    while operator.owns(lease):
        try:
            async with aiohttp.ClientSession(timeout=timeout) as s:
                async with s.get(_stream_url(), params=upstream_params(lease), allow_redirects=False) as r:
                    r.raise_for_status()
                    if not r.headers.get("Content-Type","").lower().startswith("multipart/x-mixed-replace"):
                        raise ValueError("upstream is not MJPEG")
                    async for frame, seq in _iter_mjpeg(r.content):
                        if not operator.owns(lease):
                            break
                        lease.latest=frame
                        if queue.full():queue.get_nowait()
                        queue.put_nowait((frame,seq))
        except (aiohttp.ClientError, asyncio.TimeoutError, ValueError):
            pass  # never log a URL carrying access/session identifiers
        finally:
            lease.latest=None
        if operator.owns(lease):
            await asyncio.sleep(.5)


async def stream(request):
    operator=request.app[OPERATOR]
    lease=operator.start_stream(request.query.get("sid"))
    queue=asyncio.Queue(maxsize=1)
    worker=asyncio.create_task(_read_video(operator,lease,queue))
    closed=asyncio.create_task(lease.closing.wait())
    pending=None
    resp=web.StreamResponse(headers={"Content-Type":"multipart/x-mixed-replace;boundary=frame","Cache-Control":"no-store"})
    try:
        await resp.prepare(request)
        while operator.owns(lease):
            pending=asyncio.create_task(queue.get())
            done,_=await asyncio.wait({pending,closed},return_when=asyncio.FIRST_COMPLETED)
            if closed in done or not operator.owns(lease):
                break
            frame,seq=pending.result()
            pending=None
            number=b"" if seq is None else b"X-Frame-Sequence: %d\r\n"%seq
            part=b"\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n%s\r\n"%(len(frame),number)+frame
            await asyncio.wait_for(resp.write(part),2)
    except (ConnectionError,asyncio.TimeoutError):
        pass
    finally:
        tasks=[worker,closed]+([pending] if pending else [])
        for task in tasks:task.cancel()
        await asyncio.gather(*tasks,return_exceptions=True)
        operator.end_stream(lease)
        resp.force_close()
    return resp


# ---- Sole WebSocket and independent pilot renewal -------------------------
MOTION = {1, 2, 3, 4, 101, 102, 120, 122}
STOP = '{"H":"t","N":100}'
DRIVE_NEUTRAL = '{"N":122,"D1":0,"D2":0}'
CAMERA_NEUTRAL = '{"N":123,"D1":0,"D2":0}'
PILOT_TTL = 1.5
MANUAL_TTL = .6  # N122, held by the operator and renewed every 150 ms
CAMERA_TTL = .45

def _command(data):
    if len(data.encode("utf-8")) > 95:
        return None
    try:
        obj = json.loads(data)
        if not isinstance(obj, dict):
            return None
        opcode = obj.get("N")
        # New intent opcodes use JSON whole-valued numbers, like cJSON.
        if type(opcode) is float and opcode in (122, 123):
            obj["N"] = int(opcode)
        return obj if type(obj.get("N")) is int else None
    except (ValueError, TypeError):
        return None

def _whole_number(value, lo, hi):
    return type(value) in (int, float) and lo <= value <= hi and value == int(value)


def _valid_arcade(obj):
    return all(_whole_number(obj.get(k), -1000, 1000) for k in ("D1", "D2"))


def _valid_camera_intent(obj):
    return all(_whole_number(obj.get(k), -1, 1) for k in ("D1", "D2"))


def _motion_stop(obj):
    n = obj["N"]
    return (n == 102 and obj.get("D1") == 9) or (n == 120 and
        (obj.get("D1") == 0 or obj.get("D2") == 0) and
        (obj.get("D3") == 0 or obj.get("D4") == 0)) or (n == 122 and
        _valid_arcade(obj) and abs(obj["D1"]) <= 1 and abs(obj["D2"]) <= 1)

class Control:
    """Movement permission expires independently of network/session activity."""
    def __init__(self, upstream):
        self.up=upstream
        self.pilot=False
        self.pilot_at=0.0
        self.arcade=False
        self.camera=False
        self.camera_at=0.0
        self.lock=asyncio.Lock()

    async def _send(self,data):
        if self.up.closed:return False
        try:
            await asyncio.wait_for(self.up.send_str(data),.5)
            return True
        except (ConnectionError,RuntimeError,asyncio.TimeoutError):
            await self.up.close()
            return False

    async def _expire(self,now):
        if self.pilot and now-self.pilot_at>=(MANUAL_TTL if self.arcade else PILOT_TTL):
            self.pilot=False
            if self.arcade:
                await self._send(DRIVE_NEUTRAL)
            else:
                self.camera=False
                await self._send(STOP)
        if self.camera and now-self.camera_at>=CAMERA_TTL:
            self.camera=False
            await self._send(CAMERA_NEUTRAL)

    async def send(self,data):
        async with self.lock:
            now=time.monotonic()
            await self._expire(now)
            if data=="{Heartbeat}":
                return await self._send(data) # operator connectivity, not a drive keepalive
            obj=_command(data)
            if obj is None:return False
            n=obj["N"]
            if n in (100,110):
                self.pilot=self.camera=False
                return await self._send(data)
            if n==123:
                if not _valid_camera_intent(obj):return False
                if not obj["D1"] and not obj["D2"]:
                    self.camera=False
                    return await self._send(CAMERA_NEUTRAL)
                ok=await self._send(data)
                if ok:self.camera=True;self.camera_at=now
                return ok
            if n in (5,106):
                # Explicit absolute/relative positions replace directional mode.
                ok=await self._send(data)
                if ok:self.camera=False
                return ok
            if n==121:
                if not self.pilot:return False
                ok=await self._send(data)
                if ok:self.pilot_at=now
                return ok
            if n in MOTION:
                if n == 122 and not _valid_arcade(obj):return False
                if _motion_stop(obj):
                    self.pilot=False
                    if n==122:return await self._send(DRIVE_NEUTRAL)
                    self.camera=False
                    return await self._send(STOP)
                ok=await self._send(data)
                if ok:self.pilot=True;self.pilot_at=now;self.arcade=n==122
                return ok
            return await self._send(data)

    async def tick(self):
        while not self.up.closed:
            async with self.lock:
                await self._expire(time.monotonic())
            await asyncio.sleep(.1)

    async def stop(self):
        async with self.lock:
            if self.pilot or self.camera:
                self.pilot=self.camera=False
                await self._send(STOP)


async def ws(request):
    operator=request.app[OPERATOR]
    sid=request.query.get("sid")
    if not valid_sid(sid):
        raise web.HTTPBadRequest(text="Missing or invalid cockpit session ID")
    client=web.WebSocketResponse(heartbeat=10,max_msg_size=1024)
    lease=operator.claim(sid)
    if lease is None:
        await client.prepare(request)
        await client.send_str("{session_busy}")
        await client.close(code=1008,message=b"Another cockpit is active")
        return client
    control=None
    tasks=[]
    try:
        await client.prepare(request)
        timeout=aiohttp.ClientTimeout(total=None,sock_connect=5)
        async with aiohttp.ClientSession(timeout=timeout) as s:
            async with s.ws_connect(_ws_url(),params=upstream_params(lease),heartbeat=10,max_msg_size=1024) as up:
                initial=await asyncio.wait_for(up.receive(),5)
                if initial.type!=aiohttp.WSMsgType.TEXT or initial.data!="{link_up}":
                    await client.send_str("{session_busy}" if initial.data=="{session_busy}" else "{link_down}")
                    return client
                control=Control(up)
                operator.activate(lease)
                await client.send_str("{link_up}")
                async def inbound():
                    async for m in client:
                        if m.type==aiohttp.WSMsgType.TEXT and not await control.send(m.data):
                            await asyncio.wait_for(client.send_str("{pilot_busy}"),.5)
                async def outbound():
                    async for m in up:
                        if m.type==aiohttp.WSMsgType.TEXT:
                            await asyncio.wait_for(client.send_str(m.data),.5)
                tasks=[asyncio.create_task(inbound()),asyncio.create_task(outbound()),asyncio.create_task(control.tick())]
                try:
                    await asyncio.wait(tasks,return_when=asyncio.FIRST_COMPLETED)
                finally:
                    operator.begin_close(lease)
                    for t in tasks:t.cancel()
                    await asyncio.gather(*tasks,return_exceptions=True)
                    await control.stop()
    except (ConnectionError,RuntimeError,aiohttp.ClientError,asyncio.TimeoutError):
        pass
    finally:
        operator.begin_close(lease)
        if not client.closed:
            await client.close()
        operator.control_closed(lease)
    return client


# ---- One-shot HTTP + snapshots (unchanged behavior) ------------------------

async def index(request):
    if "proxy" not in request.query:
        raise web.HTTPFound("/?proxy=1" + "".join("&"+name+"=1" for name in ("diag", "gpdebug") if request.query.get(name) == "1"))
    return web.FileResponse(DECK)


async def video_diag(request):
    with request.app[OPERATOR].http_permit(request) as lease:
        try:
            async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=3)) as s:
                async with s.get(f"{_web()}{request.path}",params=upstream_params(lease),allow_redirects=False) as r:
                    if r.status != 200 or r.content_type != "application/json":
                        return web.json_response({"error":"diagnostics unavailable"},status=502)
                    try:
                        await r.content.readexactly(8193)
                    except asyncio.IncompleteReadError as e:
                        body=e.partial
                    else:
                        return web.json_response({"error":"diagnostics too large"},status=502)
            return web.Response(body=body,content_type="application/json",headers={"Cache-Control":"no-store"})
        except (aiohttp.ClientError,asyncio.TimeoutError):
            return web.json_response({"error":"diagnostics unavailable"},status=502)


async def capture(request):
    with request.app[OPERATOR].http_permit(request) as lease:
        async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=5)) as s:
            async with s.get(f"{_web()}/capture",params=upstream_params(lease),allow_redirects=False) as r:
                body=await r.read()
                return web.Response(body=body,status=r.status,content_type=r.headers.get("Content-Type","image/jpeg").split(";")[0])


async def control(request):
    with request.app[OPERATOR].http_permit(request) as lease:
        extra={name:request.query[name] for name in ("var","val") if name in request.query}
        extra.update(upstream_params(lease))
        async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=5)) as s:
            async with s.get(f"{_web()}/control",params=extra,allow_redirects=False) as r:
                return web.Response(body=await r.read(),status=r.status,content_type=r.headers.get("Content-Type","text/plain").split(";")[0])


def _shots():
    os.makedirs(SNAP_DIR, exist_ok=True)
    return sorted((x for x in os.listdir(SNAP_DIR) if x.endswith(".jpg")), reverse=True)


async def snap(request):
    with request.app[OPERATOR].http_permit(request) as lease:
        img=lease.latest
        if img is None:
            async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=5)) as s:
                async with s.get(f"{_web()}/capture",params=upstream_params(lease),allow_redirects=False) as r:
                    if r.status!=200 or not r.headers.get("Content-Type","").startswith("image/jpeg"):
                        raise web.HTTPServiceUnavailable(text="camera unavailable")
                    img=await r.read()
        if not (img.startswith(b"\xff\xd8") and img.endswith(b"\xff\xd9")):
            raise web.HTTPBadGateway(text="invalid JPEG")
        os.makedirs(SNAP_DIR,exist_ok=True)
        name="snap-"+datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")[:-3]+".jpg"
        with open(os.path.join(SNAP_DIR,name),"wb") as f:f.write(img)
        return web.json_response({"ok":True,"file":name,"count":len(_shots())})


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
    app[OPERATOR] = Operator()
    app.router.add_get("/", index)
    app.router.add_get("/stream", stream)
    app.router.add_get("/ws", ws)
    app.router.add_get("/capture", capture)
    app.router.add_get("/video-diag", video_diag)
    app.router.add_get("/dispatch", video_diag)
    app.router.add_get("/control", control)
    app.router.add_get("/snap", snap)
    app.router.add_get("/snaps", snaps)
    app.router.add_get("/snaps/{name}", snapfile)
    print(f"tank proxy (one operator): http://127.0.0.1:{PORT}  ->  tank {TANK}")
    web.run_app(app, host="127.0.0.1", port=PORT, print=None,access_log=None)


if __name__ == "__main__":
    main()
