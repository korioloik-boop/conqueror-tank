"""Loopback diagnostic forwarding: no network or private robot credentials."""
import sys
import unittest
from pathlib import Path
from aiohttp import web, ClientSession

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import tank_proxy as p
import deck_server as d
from test_robustness import serve


class DiagnosticProxyTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.old = p.TANK, p.WEB_PORT, p.TOKEN, d.UPSTREAM, d.TOKEN
        self.requests = []
        self.reply = "ok"

        async def device(req):
            self.requests.append(dict(req.query))
            if self.reply == "large":
                return web.Response(body=b"x"*8193, content_type="application/json")
            if self.reply == "redirect":
                raise web.HTTPFound("http://invalid.local/")
            if self.reply == "missing":
                return web.Response(status=404, text="hidden")
            if req.path == "/dispatch":
                return web.json_response({"accepted": 6, "written": 4, "superseded": 1, "pending": 1})
            return web.json_response({"version": 1, "sample_us": 12000, "captured": 8, "sent": 6})
        self.runners = []
        r, port = await serve([web.get("/video-diag", device), web.get("/dispatch", device)])
        self.runners.append(r)
        p.TANK, p.WEB_PORT, p.TOKEN = "127.0.0.1", port, "mock_device_key"
        operator=p.Operator()
        self.sid="1"*32
        lease=operator.claim(self.sid);operator.activate(lease)
        r, port = await serve([web.get("/video-diag", p.video_diag), web.get("/dispatch", p.video_diag), web.get("/", p.index)],{p.OPERATOR:operator})
        self.runners.append(r)
        d.UPSTREAM, d.TOKEN = f"http://127.0.0.1:{port}", "mock_front_key"
        r, port = await serve([web.get("/video-diag", d.video_diag), web.get("/dispatch", d.video_diag), web.get("/", d.index)])
        self.runners.append(r)
        self.front = f"http://127.0.0.1:{port}"
        self.client = ClientSession()

    async def asyncTearDown(self):
        await self.client.close()
        for r in reversed(self.runners):
            await r.cleanup()
        p.TANK,p.WEB_PORT,p.TOKEN,d.UPSTREAM,d.TOKEN = self.old

    async def get_diag(self, authorized=True):
        return await self.client.get(self.front + "/video-diag", params={"sid":self.sid,**({"k":"mock_front_key"} if authorized else {})})

    async def test_authorized_read_only_diagnostics(self):
        async with await self.get_diag(False) as r:
            self.assertEqual(r.status, 403)
        self.assertEqual(self.requests, [])
        async with await self.get_diag() as r:
            self.assertEqual(r.status, 200)
            self.assertEqual(r.headers.get("Cache-Control"), "no-store")
            self.assertEqual((await r.json())["sent"], 6)
        self.assertEqual(self.requests, [{"k":"mock_device_key","sid":self.sid}])

    async def test_dispatch_diagnostics_keep_session_gate(self):
        async with self.client.get(self.front + "/dispatch", params={"sid": self.sid}) as r:
            self.assertEqual(r.status, 403)
        self.assertEqual(self.requests, [])
        async with self.client.get(self.front + "/dispatch", params={"sid": self.sid, "k": "mock_front_key"}) as r:
            self.assertEqual(r.status, 200)
            self.assertEqual(await r.json(), {"accepted": 6, "written": 4, "superseded": 1, "pending": 1})
        self.assertEqual(self.requests, [{"k": "mock_device_key", "sid": self.sid}])

    async def test_upstream_failures_are_bounded(self):
        for kind in ("large", "redirect", "missing"):
            self.reply = kind
            async with await self.get_diag() as r:
                self.assertEqual(r.status, 502)
                self.assertIn("error", await r.json())
                self.assertNotIn("hidden", await r.text())

    async def test_login_redirect_keeps_safe_debug_flags(self):
        async with self.client.get(self.front + "/", params={"k":"mock_front_key","diag":"1","gpdebug":"1","other":"ignored"}, allow_redirects=False) as r:
            self.assertEqual(r.status, 302)
            self.assertEqual(r.headers["Location"],"/?proxy=1&diag=1&gpdebug=1")
            self.assertIn("HttpOnly", r.headers["Set-Cookie"])
            self.assertNotIn("mock_front_key", r.headers["Location"])
