#!/usr/bin/env python3
"""Mock Conqueror tank for deck development. Web 8080, stream 8081, ws 8082.

Serves deck/index.html at /, a gray test frame at /capture and as a slow
MJPEG loop at /stream, and answers WS commands the way the UNO would.
"""
import asyncio
import base64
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


def _bump(d, delta, label):
    with _lock:
        d["n"] += delta
        d["max"] = max(d["max"], d["n"])
        print(f"[{label}] active={d['n']} max={d['max']}", flush=True)


class Web(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        if self.path.startswith("/capture"):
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
        self.end_headers()
        try:
            while True:
                self.wfile.write(b"\r\n--frame\r\nContent-Type: image/jpeg\r\n"
                                 b"Content-Length: %d\r\n\r\n" % len(FRAME))
                self.wfile.write(FRAME)
                time.sleep(0.2)
        except (BrokenPipeError, ConnectionResetError):
            pass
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
