"""Loopback integration tests, no robot is accessed."""
import asyncio
import gzip
import json
import pathlib
import re
import sys
import unittest
from aiohttp import web, ClientSession

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import tank_proxy as p
import deck_server as d
from mock_tank import FRAME


async def serve(routes, data=None):
    app = web.Application()
    for k, v in (data or {}).items():
        app[k] = v
    app.add_routes(routes)
    runner = web.AppRunner(app, shutdown_timeout=0.1)
    await runner.setup()
    site = web.TCPSite(runner, "127.0.0.1", 0)
    await site.start()
    port = site._server.sockets[0].getsockname()[1]
    return runner, port


async def until(predicate, timeout=3):
    async with asyncio.timeout(timeout):
        while not predicate():
            await asyncio.sleep(.02)


class Reader:
    def __init__(self, chunks):
        self.chunks = iter(chunks)
    async def read(self, n):
        return next(self.chunks, b"")


def part(frame=FRAME):
    return b"\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n" % len(frame) + frame


class ParserTests(unittest.IsolatedAsyncioTestCase):
    async def test_split_frames(self):
        blob = part() * 2
        f = [x async for x in p._iter_mjpeg(Reader([blob[:23], blob[23:97], blob[97:]]))]
        self.assertEqual(f, [FRAME, FRAME])
    async def test_corrupt_and_oversize(self):
        for blob in (b"x" * (p.MAX_HEADER+1), b"Content-Length: 99999999\r\n\r\n", part(b"nope")):
            with self.assertRaises(ValueError):
                await anext(p._iter_mjpeg(Reader([blob])))
    async def test_embedded_ui_matches(self):
        data = bytes(int(x,16) for x in re.findall(r"0x([a-fA-F0-9]{2})",(ROOT/"esp32-cam-sta/deck_html.h").read_text()))
        self.assertEqual(gzip.decompress(data), (ROOT/"deck/index.html").read_bytes())


class LiveProxyTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.stats = {"streams":0, "websockets":0}
        self.commands = []
        self.runs = []
        async def camera_stream(req):
            self.stats["streams"] += 1
            r = web.StreamResponse(headers={"Content-Type":"multipart/x-mixed-replace;boundary=frame"})
            await r.prepare(req)
            try:
                while True:
                    await r.write(part())
                    await asyncio.sleep(.02)
            except (ConnectionError, asyncio.CancelledError):
                return r
        async def camera_ws(req):
            self.stats["websockets"] += 1
            ws = web.WebSocketResponse()
            await ws.prepare(req)
            async for msg in ws:
                self.commands.append(msg.data)
            return ws
        runner, port = await serve([web.get("/stream", camera_stream),web.get("/ws",camera_ws)])
        self.runs.append(runner)
        self.old = p.TANK,p.STREAM_PORT,p.WS_PORT,p.TOKEN,d.UPSTREAM,d.TOKEN
        p.TANK="127.0.0.1";p.STREAM_PORT=port;p.WS_PORT=port;p.TOKEN="test"
        self.sh=p.StreamHub(); self.wh=p.WsHub()
        r, self.pp = await serve([web.get("/stream",p.stream),web.get("/ws",p.ws)],{"streamhub":self.sh,"wshub":self.wh})
        self.runs.append(r)
        d.UPSTREAM=f"http://127.0.0.1:{self.pp}"; d.TOKEN="test"
        r,self.dp=await serve([web.get("/ws",d.ws)])
        self.runs.append(r)
        self.client=ClientSession()

    async def asyncTearDown(self):
        await self.client.close()
        for r in reversed(self.runs):
            await r.cleanup()
        for hub in (self.sh,self.wh):
            hub.clients.clear()
            if hub.task:
                task=hub.task
                task.cancel()
                await asyncio.gather(task,return_exceptions=True)
        p.TANK,p.STREAM_PORT,p.WS_PORT,p.TOKEN,d.UPSTREAM,d.TOKEN=self.old

    async def peer(self, deck=False):
        port=self.dp if deck else self.pp
        ws=await self.client.ws_connect(f"http://127.0.0.1:{port}/ws" + ("?k=test" if deck else ""))
        async with asyncio.timeout(3):
            while (await ws.receive()).data != "{link_up}":
                pass
        return ws

    async def test_stream_one_upstream_and_bounded_queue(self):
        a,b=await self.sh.subscribe(),await self.sh.subscribe()
        self.assertEqual(await asyncio.wait_for(a.get(),2), FRAME)
        await asyncio.sleep(.09)
        self.assertEqual(self.stats["streams"],1)
        self.assertEqual(b.qsize(),1)
        self.sh.unsubscribe(a); self.sh.unsubscribe(b)
        await until(lambda:self.sh.task is None)
        self.assertIsNone(self.sh.latest)

    async def test_stalled_open_stream_reconnects(self):
        requests = 0
        async def stall_once(req):
            nonlocal requests
            requests += 1
            r = web.StreamResponse(headers={"Content-Type":"multipart/x-mixed-replace;boundary=frame"})
            await r.prepare(req)
            try:
                await r.write(part())
                if requests == 1: # silent, still-open socket; no ConnectionResetError yet
                    await asyncio.sleep(10)
                else:
                    while True:
                        await r.write(part())
                        await asyncio.sleep(.03)
            except (ConnectionError, asyncio.CancelledError):
                return r
            return r
        runner, port=await serve([web.get("/stream",stall_once)])
        self.runs.append(runner)
        p.STREAM_PORT=port
        q=await self.sh.subscribe()
        self.assertEqual(await asyncio.wait_for(q.get(),2),FRAME)
        self.assertEqual(await asyncio.wait_for(q.get(),9),FRAME)
        self.assertGreaterEqual(requests,2)
        self.sh.unsubscribe(q)
        await until(lambda:self.sh.task is None)

    async def test_pilot_expiry_and_no_viewer_stop(self):
        pilot, viewer=await self.peer(),await self.peer()
        self.assertEqual(self.stats["websockets"],1)
        await pilot.send_str('{"N":120,"D1":100,"D2":1,"D3":100,"D4":1}')
        await until(lambda:self.wh.pilot is not None)
        await viewer.send_str('{"N":102,"D1":4}')
        self.assertEqual((await viewer.receive()).data,"{pilot_busy}")
        await viewer.close()
        await until(lambda:len(self.wh.clients)==1)
        self.assertNotIn(p.STOP,self.commands)
        await pilot.send_str("{Heartbeat}") # must not extend movement
        await pilot.send_str('{"H":"d","N":21,"D1":2}')
        await until(lambda:p.STOP in self.commands,3)
        self.assertIsNone(self.wh.pilot)
        self.assertGreaterEqual(sum('"N":21' in x for x in self.commands),1)
        self.assertNotIn('{"N":102,"D1":4}',self.commands)
        await pilot.close()
        await until(lambda:self.wh.task is None)
        self.assertIsNone(self.wh.up)

    async def test_front_door_closes_when_client_closes(self):
        client=await self.peer(deck=True)
        await client.send_str('{"N":102,"D1":1}')
        await until(lambda:self.wh.pilot is not None)
        await client.close()
        await until(lambda:p.STOP in self.commands)
        await until(lambda:self.wh.task is None)
        self.assertIsNone(self.wh.up)

    async def test_pilot_keepalive_only_owner(self):
        a,b=await self.peer(),await self.peer()
        await a.send_str('{"N":102,"D1":1}')
        await until(lambda:self.wh.pilot is not None)
        await asyncio.sleep(.9)
        await a.send_str('{"N":121}')
        await asyncio.sleep(.9)
        self.assertNotIn(p.STOP,self.commands)
        await b.send_str('{"N":121}')
        self.assertEqual((await b.receive()).data,"{pilot_busy}")
        await until(lambda:p.STOP in self.commands,2)
        await a.close();await b.close()


if __name__ == "__main__":
    unittest.main()
