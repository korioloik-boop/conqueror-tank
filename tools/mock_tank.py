#!/usr/bin/env python3
"""Mock Conqueror tank for deck development. Web 8080, stream 8081, ws 8082.

Serves deck/index.html at /, a gray test frame at /capture and as a slow
MJPEG loop at /stream, and answers WS commands the way the UNO would.
"""
import asyncio
import base64
import json
import random
import re
import threading
import time
from urllib.parse import urlsplit, parse_qs
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# 8x8 gray JPEG
FRAME = base64.b64decode(
    "/9j/4AAQSkZJRgABAQEAYABgAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRof"
    "Hh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/wAALCAAIAAgBAREA/8QAFAAB"
    "AAAAAAAAAAAAAAAAAAAAAP/EABQQAQAAAAAAAAAAAAAAAAAAAAD/2gAIAQEAAD8AfwD/2Q==")

# Instrument the single mock control and video connection.
_lock = threading.Lock()
_stream = {"n": 0, "max": 0}
_ws = {"n": 0, "max": 0}
_started = time.monotonic_ns()
_counts = {"captured": 0, "sent": 0, "send_fail": 0}


_owner=None
_live=False
_video=False
_http=0


def request_sid(path):
    value=parse_qs(urlsplit(path).query).get("sid",[""])[0]
    return value if re.fullmatch(r"[a-f0-9]{32}",value) else None


def claim(sid):
    global _owner,_live
    with _lock:
        if not sid or _owner is not None:return False
        _owner=sid;_live=True;return True


def _drain():
    global _owner
    if not _live and not _video and not _http:_owner=None


def release(sid):
    global _live
    with _lock:
        if _owner==sid:_live=False;_drain()


def admitted(sid):
    with _lock:return bool(sid and _live and _owner==sid)


def http_permit(sid,enter=True):
    global _http
    with _lock:
        if enter:
            if not sid or not _live or _owner!=sid:return False
            _http+=1;return True
        _http-=1;_drain();return True


def stream_permit(sid,enter=True):
    global _video
    with _lock:
        if enter:
            if not sid or not _live or _owner!=sid or _video:return False
            _video=True;return True
        _video=False;_drain();return True


def diagnostic_snapshot():
    """Synthetic device counters only; no actual ESP measurements."""
    with _lock:
        d = _counts.copy()
    d.update(version=1, sample_us=(time.monotonic_ns()-_started)//1000,
             capture_fail=0, duplicate=0, lock_miss=0,
             internal={"free_bytes": 175000, "min_free_bytes": 160000, "largest_free_bytes": 95000},
             psram={"free_bytes": 6800000, "min_free_bytes": 6700000, "largest_free_bytes": 6600000},
             sta_rssi_dbm=-52, sta_reconnects=0, reset_reason=1,
             sent_age={"bins":[d["sent"],0,0,0,0,0], "unknown":0}, simulated=True)
    return d


def _bump(d, delta, label):
    with _lock:
        d["n"] += delta
        d["max"] = max(d["max"], d["n"])
        print(f"[{label}] active={d['n']} max={d['max']}", flush=True)


class Web(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        path=urlsplit(self.path).path
        if path not in ("/video-diag","/capture","/health","/control"):
            self.send_response(200);self.send_header("Content-Type","text/html");self.end_headers()
            with open("deck/index.html","rb") as f:self.wfile.write(f.read())
            return
        sid=request_sid(self.path)
        if not http_permit(sid):
            self.send_error(409,"Active cockpit session required");return
        try:
            if path=="/video-diag":
                data=json.dumps(diagnostic_snapshot()).encode();kind="application/json"
            elif path=="/capture":
                data=FRAME;kind="image/jpeg"
            else:
                data=b'{"simulated":true}';kind="application/json"
            self.send_response(200);self.send_header("Content-Type",kind)
            self.send_header("Cache-Control","no-store");self.send_header("Content-Length",str(len(data)))
            self.end_headers();self.wfile.write(data)
        finally:
            http_permit(sid,False)


class Stream(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        sid=request_sid(self.path)
        if not stream_permit(sid):
            self.send_error(409,"Active cockpit session required");return
        _bump(_stream, 1, "STREAM")
        try:
            self.send_response(200)
            self.send_header("Content-Type", "multipart/x-mixed-replace;boundary=frame")
            self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()
            while admitted(sid):
                with _lock:
                    _counts["captured"] += 1
                    seq = _counts["captured"]
                self.wfile.write(b"\r\n--frame\r\nContent-Type: image/jpeg\r\n"
                                 b"Content-Length: %d\r\nX-Frame-Sequence: %d\r\n\r\n" % (len(FRAME), seq))
                self.wfile.write(FRAME)
                with _lock:
                    _counts["sent"] += 1
                    _counts["last_sent_seq"] = seq
                time.sleep(0.2)
        except (BrokenPipeError, ConnectionResetError):
            with _lock: _counts["send_fail"] += 1
        finally:
            _bump(_stream, -1, "STREAM")
            stream_permit(sid,False)


async def ws_main():
    import websockets

    async def handle(ws):
        sid=request_sid(ws.request.path)
        if not claim(sid):
            await ws.send("{session_busy}");await ws.close();return
        _bump(_ws, 1, "WS")
        try:
            await ws.send("{link_up}")
            async for msg in ws:
                if msg == "{Heartbeat}":
                    continue
                print(f"[WS-RECV] {msg}", flush=True)
                m = re.search(r'"H":"(\w+)"', msg)
                tag = m.group(1) if m else "t"
                if '"N":21' in msg:
                    await ws.send("{%s_%d}" % (tag, random.randint(8, 150)))
                else:
                    await ws.send("{%s_ok}" % tag)
        finally:
            _bump(_ws, -1, "WS")
            release(sid)

    async with websockets.serve(handle, "127.0.0.1", 8082):
        await asyncio.Future()


if __name__ == "__main__":
    threading.Thread(target=ThreadingHTTPServer(("127.0.0.1", 8080), Web).serve_forever,
                     daemon=True).start()
    threading.Thread(target=ThreadingHTTPServer(("127.0.0.1", 8081), Stream).serve_forever,
                     daemon=True).start()
    print("mock tank: web 8080, stream 8081, ws 8082")
    asyncio.run(ws_main())
