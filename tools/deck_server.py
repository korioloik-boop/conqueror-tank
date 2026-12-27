#!/usr/bin/env python3
"""Token-gated LAN front door for the single-operator tank_proxy.
The HttpOnly cookie grants LAN access; each cockpit document separately
claims its random SID via the WS. The front door forwards only that SID
and explicitly supported HTTP controls, never the browser's access key.
"""
import asyncio
import hmac
import html
import os
import re
from urllib.parse import quote

import aiohttp
from aiohttp import web

HERE = os.path.dirname(os.path.abspath(__file__))
DECK = os.path.join(HERE, "..", "deck", "index.html")
PORT = int(os.environ.get("DECK_PORT", "8791"))
UPSTREAM = os.environ.get("DECK_UPSTREAM", "http://127.0.0.1:8790")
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


COOKIE = "tank_session"


def _valid(k):
    # Compare as bytes: hmac.compare_digest raises on non-ASCII str (e.g. a
    # pasted "…" placeholder), which would 500 instead of cleanly rejecting.
    return bool(TOKEN) and hmac.compare_digest(k.encode("utf-8", "ignore"), TOKEN.encode("utf-8"))


def _authed(request):
    # Prefer the session cookie (keeps the token out of request URLs / history /
    # logs); still accept ?k so the entry link works before the cookie is set.
    return _valid(request.cookies.get(COOKIE, "")) or _valid(request.query.get("k", ""))


def _set_cookie(resp):
    resp.set_cookie(COOKIE, TOKEN, httponly=True, samesite="Strict",
                    max_age=7 * 24 * 3600, path="/")


def _deny():
    return web.Response(status=403, text="unauthorized")


async def index(request):
    k = request.query.get("k", "")
    # A valid token in the URL: stash it in an HttpOnly cookie and bounce to a
    # clean URL, so the token is not left in history / logs / referrer and the
    # deck's own requests can auth by cookie instead of query string.
    if k and _valid(k):
        resp = web.HTTPFound("/?proxy=1" + "".join("&"+name+"=1" for name in ("diag", "gpdebug") if request.query.get(name) == "1"))
        _set_cookie(resp)
        raise resp
    if "proxy" not in request.query:
        raise web.HTTPFound("/?proxy=1" + "".join("&"+name+"=1" for name in ("diag", "gpdebug") if request.query.get(name) == "1"))
    if not _authed(request):
        return _deny()
    return web.FileResponse(DECK)


def _session_params(request):
    sid=request.query.get("sid","")
    if not re.fullmatch(r"[a-f0-9]{32}",sid):
        raise web.HTTPBadRequest(text="Missing or invalid cockpit session ID")
    return {"sid":sid}


async def stream(request):
    if not _authed(request):
        return _deny()
    timeout = aiohttp.ClientTimeout(total=None, sock_read=8, sock_connect=5)
    async with aiohttp.ClientSession(timeout=timeout) as s:
        async with s.get(f"{UPSTREAM}/stream",params=_session_params(request),allow_redirects=False) as r:
            resp = web.StreamResponse(status=r.status, headers={
                "Content-Type": r.headers.get("Content-Type",
                                               "multipart/x-mixed-replace;boundary=frame"),
                "Cache-Control": "no-cache",
            })
            await resp.prepare(request)
            try:
                async for chunk in r.content.iter_any():
                    await asyncio.wait_for(resp.write(chunk), 2)
            except (ConnectionError, asyncio.TimeoutError):
                resp.force_close()
            return resp


async def ws(request):
    if not _authed(request):
        return _deny()
    params=_session_params(request)
    client = web.WebSocketResponse(heartbeat=10, max_msg_size=1024)
    await client.prepare(request)
    session = aiohttp.ClientSession()
    try:
        async with session.ws_connect(f"{UPSTREAM}/ws", params=params, heartbeat=10, max_msg_size=1024) as up:
            async def c2u():
                async for m in client:
                    if m.type == aiohttp.WSMsgType.TEXT:
                        await asyncio.wait_for(up.send_str(m.data), 0.5)

            async def u2c():
                async for m in up:
                    if m.type == aiohttp.WSMsgType.TEXT:
                        await asyncio.wait_for(client.send_str(m.data), 0.5)

            tasks = {asyncio.create_task(c2u()), asyncio.create_task(u2c())}
            try:
                await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
            finally:
                for t in tasks:
                    t.cancel()
                await asyncio.gather(*tasks, return_exceptions=True)
                await up.close()
                await client.close()
    except (aiohttp.ClientError,ConnectionError,asyncio.TimeoutError,RuntimeError):
        pass # URLs can contain access/session identifiers
    finally:
        await client.close()
        await session.close()
    return client


async def video_diag(request):
    if not _authed(request):
        return _deny()
    try:
        async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=3)) as s:
            async with s.get(f"{UPSTREAM}{request.path}",params=_session_params(request),allow_redirects=False) as r:
                if r.status==409:return web.json_response({"error":"active cockpit session required"},status=409)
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
    if not _authed(request):
        return _deny()
    async with aiohttp.ClientSession() as s:
        async with s.get(f"{UPSTREAM}/capture",params=_session_params(request),allow_redirects=False) as r:
            return web.Response(body=await r.read(), status=r.status,
                                content_type=r.headers.get("Content-Type", "image/jpeg"))


async def control(request):
    if not _authed(request):
        return _deny()
    params = _session_params(request)
    params.update({name:request.query[name] for name in ("var","val") if name in request.query})
    async with aiohttp.ClientSession() as s:
        async with s.get(f"{UPSTREAM}/control", params=params,allow_redirects=False) as r:
            return web.Response(body=await r.read(), status=r.status,
                                content_type=r.headers.get("Content-Type", "text/plain"))


async def snap(request):
    if not _authed(request):
        return _deny()
    async with aiohttp.ClientSession() as s:
        async with s.get(f"{UPSTREAM}/snap",params=_session_params(request),allow_redirects=False) as r:
            return web.Response(body=await r.read(), status=r.status,
                                content_type=r.headers.get("Content-Type", "application/json"))


def _shots():
    os.makedirs(SNAP_DIR, exist_ok=True)
    return sorted((x for x in os.listdir(SNAP_DIR) if x.endswith(".jpg")), reverse=True)


async def snaps(request):
    if not _authed(request):
        return _deny()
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
    if not _authed(request):
        return _deny()
    name = os.path.basename(request.match_info["name"])
    fp = os.path.join(SNAP_DIR, name)
    if not name.endswith(".jpg") or not os.path.isfile(fp):
        raise web.HTTPNotFound()
    return web.FileResponse(fp)


def main():
    if not TOKEN:
        raise SystemExit("no token (set TANK_TOKEN or esp32-cam-sta/secrets.h)")
    os.makedirs(SNAP_DIR, exist_ok=True)
    app = web.Application()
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
    print(f"deck server (LAN gate -> {UPSTREAM}): http://0.0.0.0:{PORT}")
    web.run_app(app, host="0.0.0.0", port=PORT, print=None,access_log=None)


if __name__ == "__main__":
    main()
