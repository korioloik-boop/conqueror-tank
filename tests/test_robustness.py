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


def part(frame=FRAME, seq=None):
    number = b"" if seq is None else b"X-Frame-Sequence: %d\r\n" % seq
    return b"\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n%s\r\n" % (len(frame), number) + frame


class ParserTests(unittest.IsolatedAsyncioTestCase):
    async def test_split_frames(self):
        blob = part() + part(seq=4294967295)
        f = [x async for x in p._iter_mjpeg(Reader([blob[:23], blob[23:97], blob[97:]]))]
        self.assertEqual(f, [(FRAME, None), (FRAME, 4294967295)])
    async def test_corrupt_and_oversize(self):
        for blob in (b"x" * (p.MAX_HEADER+1), b"Content-Length: 99999999\r\n\r\n", part(b"nope")):
            with self.assertRaises(ValueError):
                await anext(p._iter_mjpeg(Reader([blob])))
    async def test_manual_wire_integral_numeric_notation(self):
        for opcode in ("122.0", "123e0"):
            obj = p._command('{"N":'+opcode+',"D1":1.0,"D2":-1e0}')
            self.assertIn(obj["N"], (122, 123))
            self.assertTrue(p._valid_arcade(obj))
            self.assertTrue(p._valid_camera_intent(obj))
        for value in (1, 1.0, -1.0, 0.0):
            self.assertTrue(p._valid_arcade({"D1": value, "D2": value}))
            self.assertTrue(p._valid_camera_intent({"D1": value, "D2": value}))
        for invalid in ("1", True, 0.25, None):
            self.assertFalse(p._valid_arcade({"D1": invalid, "D2": 0}))
            self.assertFalse(p._valid_camera_intent({"D1": invalid, "D2": 0}))

    async def test_embedded_ui_matches(self):
        data = bytes(int(x,16) for x in re.findall(r"0x([a-fA-F0-9]{2})",(ROOT/"esp32-cam-sta/deck_html.h").read_text()))
        self.assertEqual(gzip.decompress(data), (ROOT/"deck/index.html").read_bytes())


class LiveProxyTests(unittest.IsolatedAsyncioTestCase):
    A="a"*32
    B="b"*32

    async def asyncSetUp(self):
        self.stats={"streams":0,"websockets":0}
        self.commands=[];self.runs=[];self.sent=0
        self.device=p.Operator()
        async def camera_stream(req):
            lease=self.device.start_stream(req.query.get("sid"))
            self.stats["streams"]+=1
            r=web.StreamResponse(headers={"Content-Type":"multipart/x-mixed-replace;boundary=frame"})
            try:
                await r.prepare(req)
                while self.device.owns(lease):
                    self.sent+=1
                    await r.write(part(seq=self.sent))
                    await asyncio.sleep(.03)
            except (ConnectionError,asyncio.CancelledError):
                pass
            finally:self.device.end_stream(lease)
            return r
        async def camera_ws(req):
            lease=self.device.claim(req.query.get("sid"))
            ws=web.WebSocketResponse();await ws.prepare(req)
            if lease is None:
                await ws.send_str("{session_busy}");await ws.close();return ws
            self.stats["websockets"]+=1;self.device.activate(lease)
            try:
                await ws.send_str("{link_up}")
                async for msg in ws:
                    if msg.type.name=="TEXT":self.commands.append(msg.data)
            finally:self.device.control_closed(lease)
            return ws
        async def camera_diag(req):
            with self.device.http_permit(req):
                return web.json_response({"version":1,"sample_us":5000,"captured":4})
        runner,port=await serve([web.get("/stream",camera_stream),web.get("/ws",camera_ws),web.get("/video-diag",camera_diag)])
        self.runs.append(runner)
        self.old=p.TANK,p.WEB_PORT,p.STREAM_PORT,p.WS_PORT,p.TOKEN,d.UPSTREAM,d.TOKEN
        p.TANK="127.0.0.1";p.WEB_PORT=p.STREAM_PORT=p.WS_PORT=port;p.TOKEN="test"
        self.camera_port=port
        self.operator=p.Operator()
        r,self.pp=await serve([web.get("/stream",p.stream),web.get("/ws",p.ws),web.get("/video-diag",p.video_diag)],{p.OPERATOR:self.operator})
        self.runs.append(r)
        d.UPSTREAM=f"http://127.0.0.1:{self.pp}";d.TOKEN="test"
        r,self.dp=await serve([web.get("/ws",d.ws),web.get("/stream",d.stream),web.get("/video-diag",d.video_diag)])
        self.runs.append(r)
        self.client=ClientSession()

    async def asyncTearDown(self):
        await self.client.close()
        for r in reversed(self.runs):await r.cleanup()
        p.TANK,p.WEB_PORT,p.STREAM_PORT,p.WS_PORT,p.TOKEN,d.UPSTREAM,d.TOKEN=self.old

    async def peer(self,sid,deck=False,busy=False,direct=False):
        port=self.camera_port if direct else self.dp if deck else self.pp
        q="?sid="+sid+("&k=test" if deck else "")
        ws=await self.client.ws_connect(f"http://127.0.0.1:{port}/ws"+q)
        msg=await asyncio.wait_for(ws.receive(),3)
        self.assertEqual(msg.data,"{session_busy}" if busy else "{link_up}")
        return ws

    async def request(self,path,sid,deck=False):
        port=self.dp if deck else self.pp
        return await self.client.get(f"http://127.0.0.1:{port}/{path}",params={"sid":sid,**({"k":"test"} if deck else {})})

    async def test_one_session_across_front_proxy_and_device(self):
        owner=await self.peer(self.A,deck=True)
        video=await self.request("stream",self.A,deck=True)
        self.assertEqual(video.status,200)
        self.assertIn(FRAME,await asyncio.wait_for(video.content.readexactly(len(part(seq=1))),3))
        async with await self.request("video-diag",self.A,deck=True) as diag:
            self.assertEqual(diag.status,200)
            self.assertEqual((await diag.json())["captured"],4)
        await owner.send_str('{"N":102,"D1":1}')
        await until(lambda:any('"N":102' in x for x in self.commands))
        # A second tab/device, duplicate control SID, or direct bypass is
        # rejected without disturbing the live operator or opening upstream.
        for sid,direct in ((self.B,False),(self.A,False),(self.B,True)):
            rejected=await self.peer(sid,busy=True,direct=direct);await rejected.close()
        for path,sid in (("stream",self.B),("stream",self.A),("video-diag",self.B)):
            async with await self.request(path,sid) as r:self.assertEqual(r.status,409)
        self.assertEqual(self.stats,{"streams":1,"websockets":1})
        self.assertNotIn(p.STOP,self.commands)
        await owner.close()
        await until(lambda:p.STOP in self.commands)
        await asyncio.wait_for(video.content.read(),4);video.close()
        await until(lambda:self.operator.current is None and self.device.current is None)
        before=list(self.commands)
        second=await self.peer(self.B)
        async with await self.request("video-diag",self.B) as r:self.assertEqual(r.status,200)
        await asyncio.sleep(.15)
        self.assertEqual(self.commands,before,"new operator must not replay old commands")
        await second.close()

    async def test_frame_sequence_survives_proxy_and_front_door(self):
        ws=await self.peer(self.A,deck=True)
        self.sent=100
        async with self.client.get(f"http://127.0.0.1:{self.dp}/stream",params={"sid":self.A,"k":"test"}) as r:
            frames=p._iter_mjpeg(r.content)
            async with asyncio.timeout(3):
                got=[await anext(frames) for _ in range(3)]
        self.assertEqual([frame for frame,_ in got],[FRAME]*3)
        numbers=[seq for _,seq in got]
        # The latest-frame buffer may skip numbers, never repeat or reorder them.
        self.assertGreater(numbers[0],100)
        self.assertEqual(numbers,sorted(set(numbers)))
        self.assertLessEqual(numbers[-1],self.sent)
        await ws.close()

    async def test_direct_owner_blocks_proxy_until_release(self):
        direct=await self.peer(self.A,direct=True)
        rejected=await self.peer(self.B,busy=True);await rejected.close()
        await until(lambda:self.operator.current is None)
        self.assertEqual(self.stats["websockets"],1)
        await direct.close();await until(lambda:self.device.current is None)
        next_owner=await self.peer(self.B);await next_owner.close()

    async def test_pilot_expiry_and_only_explicit_renewal(self):
        ws=await self.peer(self.A)
        await ws.send_str('{"N":102,"D1":1}')
        await until(lambda:any('"N":102' in x for x in self.commands))
        await asyncio.sleep(.9)
        await ws.send_str('{"N":121}')
        await asyncio.sleep(.8)
        self.assertNotIn(p.STOP,self.commands)
        await ws.send_str("{Heartbeat}")
        await until(lambda:p.STOP in self.commands,2)
        await ws.close()

    async def test_held_manual_drive_expires_sooner(self):
        ws=await self.peer(self.A,deck=True)
        body='{"N":122,"D1":500,"D2":0}'
        await ws.send_str(body);await until(lambda:body in self.commands)
        # Short hiccups of the network do not stop the robot.
        for _ in range(3):
            await asyncio.sleep(.4)
            await ws.send_str('{"N":121}')
        self.assertNotIn(p.DRIVE_NEUTRAL,self.commands)
        start=asyncio.get_running_loop().time()
        await until(lambda:p.DRIVE_NEUTRAL in self.commands,2)
        self.assertLess(asyncio.get_running_loop().time()-start,1.0)
        self.assertNotIn(p.STOP,self.commands)
        await ws.close()

    async def test_manual_body_demand_proxy_and_neutral(self):
        ws=await self.peer(self.A,deck=True)
        forward='{"N":122,"D1":500,"D2":0,"G":1}'
        await ws.send_str(forward)
        await until(lambda:forward in self.commands)
        await ws.send_str('{"N":121}')
        await until(lambda:'{"N":121}' in self.commands)
        await ws.send_str('{"N":122,"D1":1,"D2":-1}')
        await until(lambda:p.DRIVE_NEUTRAL in self.commands)
        after=len(self.commands)
        # A new explicit demand can drive again; release closes that lease.
        turn='{"N":122,"D1":500,"D2":50}'
        await ws.send_str(turn)
        await until(lambda:turn in self.commands[after:])
        await ws.close()
        await until(lambda:p.STOP in self.commands[after:])

    async def test_camera_direction_and_drive_neutral_are_independent(self):
        ws=await self.peer(self.A,deck=True)
        body='{"N":122,"D1":500,"D2":0}'
        look='{"N":123,"D1":-1,"D2":1}'
        await ws.send_str(body);await until(lambda:body in self.commands)
        await ws.send_str(look);await until(lambda:look in self.commands)
        await ws.send_str(p.DRIVE_NEUTRAL);await until(lambda:p.DRIVE_NEUTRAL in self.commands)
        after=len(self.commands)
        await ws.send_str(look);await until(lambda:look in self.commands[after:])
        self.assertNotIn(p.STOP,self.commands)
        await ws.send_str(body);await until(lambda:body in self.commands[after:])
        await ws.send_str(p.CAMERA_NEUTRAL);await until(lambda:p.CAMERA_NEUTRAL in self.commands)
        await ws.send_str('{"N":121}');await until(lambda:'{"N":121}' in self.commands)
        self.assertNotIn(p.STOP,self.commands)
        # Ordinary release/no next camera sample cannot keep the mount moving;
        # the drive permission remains separate until the operator releases it.
        after=len(self.commands)
        await ws.send_str(look);await until(lambda:look in self.commands[after:])
        await until(lambda:p.CAMERA_NEUTRAL in self.commands[after:],1.2)
        self.assertNotIn(p.STOP,self.commands)
        await ws.send_str(p.DRIVE_NEUTRAL)
        await until(lambda:p.DRIVE_NEUTRAL in self.commands[after:])
        after=len(self.commands)
        await ws.send_str(look);await until(lambda:look in self.commands[after:])
        await ws.close();await until(lambda:p.STOP in self.commands[after:])

    async def test_read_only_request_does_not_claim_session(self):
        async with await self.request("video-diag",self.A) as r:self.assertEqual(r.status,409)
        async with await self.request("stream",self.A) as r:self.assertEqual(r.status,409)
        self.assertIsNone(self.operator.current)
        self.assertEqual(self.stats,{"streams":0,"websockets":0})


if __name__ == "__main__":
    unittest.main()
