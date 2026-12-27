#!/usr/bin/env python3
"""Drive the Conqueror tank over its ESP32 WebSocket bridge.

Commands are JSON blobs the UNO firmware already parses; replies are brace
blobs like {d_37}, tagged by the command's H field.
"""
import argparse
import asyncio
import json
import os
import re
import sys
import urllib.request
import urllib.parse
import secrets

DIRS = {"fwd": 1, "back": 2, "left": 3, "right": 4,
        "fl": 5, "bl": 6, "fr": 7, "br": 8, "stop": 9}
MODES = {"line": 1, "obstacle": 2, "follow": 3, "standby": None}


def build_cmd(n, tag="t", **fields):
    cmd = {"H": tag, "N": n}
    for k, v in fields.items():
        if v is not None:
            cmd[k] = v
    return json.dumps(cmd, separators=(",", ":"))


def parse_reply(blob):
    m = re.fullmatch(r"\{([A-Za-z0-9]+)_(.+)\}", blob)
    if m:
        return m.group(1), m.group(2)
    return None, blob.strip("{}")


def ws_url(host, token, sid=None):
    query={"sid":sid or secrets.token_hex(16)}
    if token:query["k"]=token
    return f"ws://{host}:82/ws?"+urllib.parse.urlencode(query)


class SessionBusy(RuntimeError):
    pass


async def ws_connect(url, tries=4, open_timeout=8):
    """Wait for explicit admission; never replay a command or retry a busy owner."""
    import websockets
    last=None
    for _ in range(tries):
        ws=None
        try:
            ws=await websockets.connect(url,open_timeout=open_timeout)
            status=await asyncio.wait_for(ws.recv(),open_timeout)
            if status=="{session_busy}":
                raise SessionBusy("Another cockpit is active; disconnect it before using the CLI.")
            if status!="{link_up}":
                raise ConnectionError("Cockpit session not admitted")
            return ws
        except SessionBusy:
            if ws:await ws.close()
            raise
        except Exception as e:
            last=e
            if ws:await ws.close()
            await asyncio.sleep(1)
    raise RuntimeError("Could not establish cockpit session") from None


async def snapshot(url, host, token, sid, filename):
    # Keep the admitted command socket open during the short HTTP capture.
    query={"sid":sid}
    if token:query["k"]=token
    capture=f"http://{host}/capture?"+urllib.parse.urlencode(query)
    ws=await ws_connect(url)
    async with ws:
        def save():
            with urllib.request.urlopen(capture,timeout=5) as r:
                body=r.read(2*1024*1024+1)
            if len(body)>2*1024*1024 or not (body.startswith(b"\xff\xd8") and body.endswith(b"\xff\xd9")):
                raise RuntimeError("Invalid snapshot")
            with open(filename,"wb") as file:file.write(body)
        await asyncio.to_thread(save)


async def ws_send(url, payloads, want_tag=None, timeout=4.0):
    ws = await ws_connect(url)
    async with ws:
        for p in payloads:
            await ws.send(p)
        if want_tag is None:
            await asyncio.sleep(0.2)  # let the frames flush
            return None
        buf = ""
        async def reader():
            nonlocal buf
            while True:
                buf += await ws.recv()
                m = re.search(r"\{%s_[^}]*\}" % want_tag, buf)
                if m:
                    return m.group(0)
        return await asyncio.wait_for(reader(), timeout)


async def hold_command(url, payload, ms):
    if ms <= 0:
        raise ValueError("duration must be positive")
    ws = await ws_connect(url)
    async with ws:
        await ws.send(payload)
        try:
            remaining = ms / 1000
            while remaining > 0:
                step = min(0.35, remaining)
                await asyncio.sleep(step)
                remaining -= step
                if remaining > 0:
                    await ws.send(build_cmd(121))
        finally:
            await ws.send(build_cmd(100))

async def drive_timed(url, d1, ms):
    await hold_command(url, build_cmd(102, D1=d1), ms)

def main(argv=None):
    ap = argparse.ArgumentParser(prog="tankctl")
    ap.add_argument("--host", default=os.environ.get("TANK_HOST", "conqueror.local"))
    ap.add_argument("--token", default=os.environ.get("TANK_TOKEN", ""))
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("drive"); d.add_argument("dir", choices=DIRS)
    d.add_argument("--ms", type=int, default=500, help="drive this long, then stop (default 500 ms)")
    sub.add_parser("stop")
    m = sub.add_parser("mode"); m.add_argument("name", choices=MODES); m.add_argument("--ms", type=int, default=1000, help="hold mode until duration expires")
    s = sub.add_parser("servo")
    s.add_argument("servo", type=int, choices=[1, 2]); s.add_argument("angle", type=int)
    l = sub.add_parser("led")
    l.add_argument("r", type=int); l.add_argument("g", type=int); l.add_argument("b", type=int)
    l.add_argument("--seq", type=int, default=0)
    sub.add_parser("dist")
    n = sub.add_parser("snap"); n.add_argument("file")
    r = sub.add_parser("raw"); r.add_argument("json")
    a = ap.parse_args(argv)
    sid=secrets.token_hex(16)
    url = ws_url(a.host, a.token, sid)

    if a.cmd == "drive":
        asyncio.run(drive_timed(url, DIRS[a.dir], a.ms))
    elif a.cmd == "stop":
        asyncio.run(ws_send(url, [build_cmd(102, D1=9), build_cmd(100)]))
    elif a.cmd == "mode":
        d1 = MODES[a.name]
        blob = build_cmd(100) if d1 is None else build_cmd(101, D1=d1)
        if d1 is None:
            asyncio.run(ws_send(url, [blob]))
        else:
            asyncio.run(hold_command(url, blob, a.ms))
    elif a.cmd == "servo":
        asyncio.run(ws_send(url, [build_cmd(5, D1=a.servo, D2=a.angle)]))
    elif a.cmd == "led":
        asyncio.run(ws_send(url, [build_cmd(8, D1=a.seq, D2=a.r, D3=a.g, D4=a.b)]))
    elif a.cmd == "dist":
        reply = asyncio.run(ws_send(url, [build_cmd(21, tag="d", D1=2)], want_tag="d"))
        print(parse_reply(reply)[1] + " cm")
    elif a.cmd == "snap":
        asyncio.run(snapshot(url,a.host,a.token,sid,a.file))
        print(a.file)
    elif a.cmd == "raw":
        asyncio.run(ws_send(url, [a.json]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
