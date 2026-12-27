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
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# 8x8 gray JPEG
FRAME = base64.b64decode(
    "/9j/4AAQSkZJRgABAQEAYABgAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRof"
    "Hh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/wAALCAAIAAgBAREA/8QAFAAB"
    "AAAAAAAAAAAAAAAAAAAAAP/EABQQAQAAAAAAAAAAAAAAAAAAAAD/2gAIAQEAAD8AfwD/2Q==")

# Concurrency instrumentation: prove the multiplexing proxy only opens ONE
# upstream stream + ONE upstream ws no matter how many browsers connect.
_lock = threading.Lock()
_stream = {"n": 0, "max": 0}
_ws = {"n": 0, "max": 0}
_started = time.monotonic_ns()
_counts = {"captured": 0, "sent": 0, "send_fail": 0}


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
        if self.path.startswith("/video-diag"):
            data = json.dumps(diagnostic_snapshot()).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        elif self.path.startswith("/capture"):
            self.send_response(200)
            self.send_header("Content-Type", "image/jpeg")
            self.end_headers()
            self.wfile.write(FRAME)
        else:
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.end_headers()
            with open("deck/index.html", "rb") as f:
                self.wfile.write(f.read())


class Stream(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        _bump(_stream, 1, "STREAM")
        self.send_response(200)
        self.send_header("Content-Type", "multipart/x-mixed-replace;boundary=frame")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        try:
            while True:
                with _lock: _counts["captured"] += 1
                self.wfile.write(b"\r\n--frame\r\nContent-Type: image/jpeg\r\n"
                                 b"Content-Length: %d\r\n\r\n" % len(FRAME))
                self.wfile.write(FRAME)
                with _lock: _counts["sent"] += 1
                time.sleep(0.2)
        except (BrokenPipeError, ConnectionResetError):
            with _lock: _counts["send_fail"] += 1
        finally:
            _bump(_stream, -1, "STREAM")


async def ws_main():
    import websockets

    async def handle(ws):
        _bump(_ws, 1, "WS")
        try:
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

    async with websockets.serve(handle, "127.0.0.1", 8082):
        await asyncio.Future()


if __name__ == "__main__":
    threading.Thread(target=ThreadingHTTPServer(("127.0.0.1", 8080), Web).serve_forever,
                     daemon=True).start()
    threading.Thread(target=ThreadingHTTPServer(("127.0.0.1", 8081), Stream).serve_forever,
                     daemon=True).start()
    print("mock tank: web 8080, stream 8081, ws 8082")
    asyncio.run(ws_main())
