#!/usr/bin/env python3
"""Optional real Chromium smoke test using only a synthetic loopback robot.
Usage: python tools/cockpit_browser_smoke.py --chrome /path/to/chrome-headless-shell
Use --screenshots build/ui-smoke to retain mock preview PNGs.
"""
import argparse, asyncio, json, base64, tempfile, subprocess, socket
from pathlib import Path
from aiohttp import web, ClientSession
from mock_tank import FRAME, diagnostic_snapshot, _counts, _lock
import tank_proxy as bridge
ROOT=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("--chrome",required=True,type=Path,help="installed Chromium/headless shell executable")
parser.add_argument("--jpeg",type=Path,help="optional synthetic JPEG to use, instead of the default gray mock")
parser.add_argument("--screenshots",type=Path)
args=parser.parse_args()
image=args.jpeg.read_bytes() if args.jpeg else FRAME
commands=[]
if args.screenshots:args.screenshots.mkdir(parents=True,exist_ok=True)

def consecutive_sockets():
  for _ in range(30):
    sockets=[]
    try:
      first=socket.socket();sockets.append(first);first.bind(("127.0.0.1",0));port=first.getsockname()[1]
      for offset in (1,2):
        s=socket.socket();sockets.append(s);s.bind(("127.0.0.1",port+offset))
      return port,sockets
    except (OSError,OverflowError):
      for s in sockets:s.close()
  raise RuntimeError("Cannot reserve three consecutive loopback ports")


async def main():
  device=bridge.Operator()
  async def home(r):return web.FileResponse(ROOT/"deck/index.html")
  async def stream(r):
    lease=device.start_stream(r.query.get("sid"))
    s=web.StreamResponse(headers={"Content-Type":"multipart/x-mixed-replace; boundary=frame","Access-Control-Allow-Origin":"*"})
    try:
      await s.prepare(r)
      while device.owns(lease):
        with _lock:_counts["captured"]+=1;number=_counts["captured"]
        await s.write(b"\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\nX-Frame-Sequence: %d\r\n\r\n"%(len(image),number)+image)
        with _lock:_counts["sent"]+=1;_counts["last_sent_seq"]=number
        await asyncio.sleep(.1)
    except (ConnectionResetError,asyncio.CancelledError):pass
    finally:device.end_stream(lease)
    return s
  async def diag(r):
    with device.http_permit(r):return web.json_response(diagnostic_snapshot())
  async def websocket(r):
    lease=device.claim(r.query.get("sid"))
    s=web.WebSocketResponse();await s.prepare(r)
    if lease is None:
      await s.send_str("{session_busy}");await s.close();return s
    device.activate(lease)
    try:
      await s.send_str("{link_up}")
      async for m in s:
        if m.data=="{Heartbeat}":continue
        try:commands.append(json.loads(m.data))
        except (ValueError,TypeError):pass
    finally:device.control_closed(lease)
    return s
  app=web.Application()
  for path,fn in [("/",home),("/stream",stream),("/video-diag",diag),("/ws",websocket)]:app.router.add_get(path,fn)
  runner=web.AppRunner(app,access_log=None,shutdown_timeout=.1);await runner.setup()
  port,sockets=consecutive_sockets()
  for sock in sockets:await web.SockSite(runner,sock).start()
  bridge.TANK="127.0.0.1";bridge.WEB_PORT=port;bridge.STREAM_PORT=port+1;bridge.WS_PORT=port+2;bridge.TOKEN="synthetic-key"
  proxy=web.Application();operator=bridge.Operator();proxy[bridge.OPERATOR]=operator
  for path,fn in [("/",bridge.index),("/stream",bridge.stream),("/video-diag",bridge.video_diag),("/ws",bridge.ws)]:proxy.router.add_get(path,fn)
  proxy_runner=web.AppRunner(proxy,access_log=None,shutdown_timeout=.1);await proxy_runner.setup()
  proxy_site=web.TCPSite(proxy_runner,"127.0.0.1",0);await proxy_site.start()
  proxy_port=proxy_site._server.sockets[0].getsockname()[1]
  async def drained():
    for _ in range(60):
      if operator.current is None and device.current is None:return
      await asyncio.sleep(.1)
    raise AssertionError("Session did not drain")
  chrome=args.chrome.resolve()
  with tempfile.TemporaryDirectory() as profile:
    p=subprocess.Popen([str(chrome),"--headless","--no-sandbox","--disable-dev-shm-usage","--disable-background-networking","--disable-component-update","--no-first-run","--disable-sync","--remote-debugging-address=127.0.0.1","--remote-debugging-port=0","--user-data-dir="+profile,"--window-size=1440,900","about:blank"],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    try:
      pf=Path(profile,"DevToolsActivePort")
      for _ in range(120):
        if pf.exists():break
        await asyncio.sleep(.1)
      debug=pf.read_text().splitlines()[0]
      async with ClientSession() as client:
        tabs=await (await client.get(f"http://127.0.0.1:{debug}/json/list")).json()
        async with client.ws_connect(tabs[0]["webSocketDebuggerUrl"], max_msg_size=10*1024*1024) as ws:
          seq=0;errors=[]
          async def call(method,params=None):
            nonlocal seq
            seq+=1;await ws.send_json({"id":seq,"method":method,"params":params or {}})
            while True:
              j=await ws.receive_json()
              if j.get("method")=="Runtime.exceptionThrown": errors.append(j["params"]["exceptionDetails"])
              if j.get("id")==seq:
                if "error" in j:raise RuntimeError(j["error"])
                return j["result"]
          async def ev(expression):
            r=await call("Runtime.evaluate",{"expression":expression,"returnByValue":True,"awaitPromise":True})
            if "exceptionDetails" in r:raise RuntimeError(r["exceptionDetails"])
            return r["result"].get("value")
          async def until(expression,timeout=8):
            for _ in range(int(timeout*10)):
              v=await ev(expression)
              if v:return v
              await asyncio.sleep(.1)
            raise AssertionError(expression)
          async def click(selector):
            x,y=await ev(f'(()=>{{const r=document.querySelector({json.dumps(selector)}).getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]}})()')
            await call("Input.dispatchMouseEvent",{"type":"mousePressed","x":x,"y":y,"button":"left","clickCount":1})
            await call("Input.dispatchMouseEvent",{"type":"mouseReleased","x":x,"y":y,"button":"left","clickCount":1})
          async def key(k,code,num,up=False):
            await call("Input.dispatchKeyEvent",{"type":"keyUp" if up else "keyDown","key":k,"code":code,"windowsVirtualKeyCode":num})
          async def screenshot(name):
            if not args.screenshots:return
            r=await call("Page.captureScreenshot",{"format":"png","captureBeyondViewport":False})
            (args.screenshots/name).write_bytes(base64.b64decode(r["data"]))
          await call("Runtime.enable");await call("Page.enable")
          await call("Page.addScriptToEvaluateOnNewDocument",{"source":"window.__pads=[];Object.defineProperty(navigator,'getGamepads',{value:()=>window.__pads});"})
          await call("Page.navigate",{"url":f"http://127.0.0.1:{proxy_port}/?proxy=1&diag=1"})
          await call("Page.bringToFront")
          await until("typeof canPilot==='function' && canPilot()")
          await until("document.getElementById('captureFps').textContent.endsWith('fps')")
          await until("/Last picture #\\d+ · camera sent #\\d+/.test(diagMore.textContent)")
          print("browser video/diagnostics",await ev("[captureFps.textContent,sendFps.textContent,rxFps.textContent,displayFps.textContent]"),flush=True)
          start=len(commands)
          await click("#centerbtn");await asyncio.sleep(.2)
          assert any(c.get("N")==5 and c.get("D1")==3 for c in commands[start:])
          await key("w","KeyW",87);await asyncio.sleep(.15)
          assert any(c.get("N")==122 and c.get("D1")==502 for c in commands)
          start=len(commands)
          await key("a","KeyA",65);await asyncio.sleep(.45)
          turns=[c["D2"] for c in commands[start:] if c.get("N")==122 and c.get("D2",0)<0]
          assert len(turns)>=2 and -159<turns[0]<0 and turns[-1]==-159,turns
          start=len(commands)
          await key("a","KeyA",65,True);await asyncio.sleep(.2)
          assert any(c.get("N")==122 and c["D1"]==502 and c["D2"]==0 for c in commands[start:])
          await key("w","KeyW",87,True);await asyncio.sleep(.15)
          assert any(c.get("N")==122 and c.get("D1")==0 and c.get("D2")==0 for c in commands)
          await screenshot("cockpit-desktop-mock.png")
          # Real trusted pointer/fullscreen UI actions, not synthetic DOM events.
          await click("#fullscreenBtn")
          physical_capture=False
          try:
            await until("Boolean(document.fullscreenElement)",2)
            x,y=await ev("(()=>{const r=feed.getBoundingClientRect();return [r.x+r.width*.55,r.y+r.height*.30]})()")
            await call("Input.dispatchMouseEvent",{"type":"mousePressed","x":x,"y":y,"button":"left","clickCount":1})
            await call("Input.dispatchMouseEvent",{"type":"mouseReleased","x":x,"y":y,"button":"left","clickCount":1})
            await until("locked()",2)
            physical_capture=True
            await call("Input.dispatchMouseEvent",{"type":"mouseWheel","x":x,"y":y,"deltaX":0,"deltaY":-120})
            await until("selectedCap===60")
            await key("ArrowUp","ArrowUp",38);await asyncio.sleep(.25);await key("ArrowUp","ArrowUp",38,True)
            assert any(c.get("N")==123 and c.get("D1")==0 and c.get("D2")==-1 for c in commands)
            assert any(c.get("N")==123 and c.get("D1")==0 and c.get("D2")==0 for c in commands)
            await key("w","KeyW",87);await asyncio.sleep(.15)
            await key("Escape","Escape",27);await until("!locked()")
            await key("w","KeyW",87,True)
          except AssertionError as e:
            if physical_capture:raise
            print("headless fullscreen/pointer lock unavailable:",e,flush=True)
          if await ev("Boolean(document.fullscreenElement)"):await ev("document.exitFullscreen()")
          await until("!document.fullscreenElement")
          await click('button[data-profile="gamepad"]')
          await ev("window.__pad={index:0,id:'Synthetic DS4',connected:true,mapping:'standard',axes:[0,-1,0,0],buttons:Array.from({length:17},()=>({pressed:false}))};__pads=[__pad]")
          before=len([c for c in commands if c["N"]==122]);await asyncio.sleep(.4)
          assert len([c for c in commands if c["N"]==122])==before
          await ev("__pad.axes=[0,0,0,0]");await asyncio.sleep(.25)
          start=len(commands)
          await ev("__pad.axes=[0,-.675,0,0]");await asyncio.sleep(.3)
          assert any(c.get("N")==122 and c.get("D1")==500 for c in commands[start:])
          assert await ev("speedGauge.getAttribute('aria-valuenow')")=="50"
          # A left-stick turn beyond the straight zone transmits a signed body turn demand.
          # The right stick still requests camera motion independently.
          start=len(commands)
          await ev("__pad.axes=[.2,-.675,.8,0]");await asyncio.sleep(.45)
          turn=[c for c in commands[start:] if c.get("N")==122]
          assert turn and turn[-1]["D1"]>0 and turn[-1]["D2"]>0
          assert "D3" not in turn[-1] and "D4" not in turn[-1]
          assert any(c.get("N")==123 and c.get("D1")==-1 and c.get("D2")==0 for c in commands[start:])
          start=len(commands)
          await ev("__pad.axes=[0,0,.8,0]");await asyncio.sleep(.35)
          assert any(c.get("N")==122 and c.get("D1")==0 and c.get("D2")==0 for c in commands[start:])
          assert any(c.get("N")==123 and c.get("D1")==-1 for c in commands[start:])
          start=len(commands)
          await ev("__pad.axes=[0,-.675,0,0]");await asyncio.sleep(.25)
          assert any(c.get("N")==122 and c.get("D1")==500 for c in commands[start:])
          assert any(c.get("N")==123 and c.get("D1")==0 and c.get("D2")==0 for c in commands[start:])
          start=len(commands)
          await ev("__pad.buttons[2].pressed=true");await asyncio.sleep(.3)
          assert any(c.get("N")==5 and c.get("D1")==3 and c.get("D2")==90 for c in commands[start:])
          await ev("__pad.buttons[2].pressed=false;__pad.axes=[0,0,0,0]");await asyncio.sleep(.2)
          await ev("__pad.axes[1]=-1");await until("speedGauge.getAttribute('aria-valuenow')==='100'")
          start=len(commands)
          await ev("__pad.buttons[3].pressed=true")
          await until("speedGauge.getAttribute('aria-valuenow')==='0'")
          await asyncio.sleep(.2)
          assert any(c.get("N")==100 for c in commands[start:])
          assert await ev("document.getElementById('gpmode')===null")
          await ev("__pads=[]")
          await click('button[data-profile="keyboard"]')
          # Actual second page, separate random ID, through the real proxy.
          target=await call("Target.createTarget",{"url":f"http://127.0.0.1:{proxy_port}/?proxy=1&diag=1"})
          tablist=await (await client.get(f"http://127.0.0.1:{debug}/json/list")).json()
          second=next(t for t in tablist if t["id"]==target["targetId"])
          async with client.ws_connect(second["webSocketDebuggerUrl"]) as ws2:
            seq2=0
            async def ev2(expression):
              nonlocal seq2
              seq2+=1
              await ws2.send_json({"id":seq2,"method":"Runtime.evaluate","params":{"expression":expression,"returnByValue":True}})
              while True:
                j=await ws2.receive_json()
                if j.get("id")==seq2:return j["result"]["result"].get("value")
            async def until2(expression):
              for _ in range(80):
                if await ev2(expression):return
                await asyncio.sleep(.1)
              raise AssertionError(expression)
            await until2("document.getElementById('lamp')?.textContent==='SESSION BUSY'")
            assert await ev("wsUp")
            assert await ev2("!wsUp && !wantsSession && videoAbort===null")
            assert await ev2("sid")!=await ev("sid")
            # Closing the original does not automatically transfer to the rejected tab.
            await ev("disconnectSession()")
            await drained()
            await asyncio.sleep(.2)
            assert await ev2("!wsUp && !wantsSession")
            count=len([c for c in commands if c["N"] in (102,120,121,122,123)])
            await ev2("document.getElementById('sessionBtn').click()")
            await until2("wsUp&&videoFresh")
            assert len([c for c in commands if c["N"] in (102,120,121,122,123)])==count
            await ev2("disconnectSession()")
            await drained()
          await call("Target.closeTarget",{"targetId":target["targetId"]})
          await call("Page.bringToFront")
          print("Two real tabs: refusal, explicit release/Retry, no replay",flush=True)
          await call("Emulation.setDeviceMetricsOverride",{"width":390,"height":844,"deviceScaleFactor":1,"mobile":True})
          await call("Emulation.setTouchEmulationEnabled",{"enabled":True})
          await call("Page.reload");await until("typeof canPilot==='function' && canPilot()")
          await until("document.body.dataset.profile==='touch'")
          assert await ev("document.documentElement.scrollWidth <= innerWidth")
          assert await ev("getComputedStyle(document.getElementById('touchDrive')).display!=='none'")
          await ev("setDiagnostics(false)")
          await screenshot("cockpit-mobile-mock.png")
          await call("Emulation.setTouchEmulationEnabled",{"enabled":False})
          await call("Emulation.clearDeviceMetricsOverride")
          await ev("disconnectSession()");await drained()
          await call("Page.navigate",{"url":f"http://127.0.0.1:{port}/?diag=1"})
          await until("typeof canPilot==='function' && canPilot()")
          await until("captureFps.textContent.endsWith('fps')")
          assert await ev("!proxyMode")
          assert not errors,errors[:1]
          print("Real browser: direct + proxy, desktop, responsive phone, WS keyboard, synthetic standard DS4 neutral/disconnect, Square Center and Triangle STOP; pointer-lock="+str(physical_capture),flush=True)
    finally:
      p.terminate();p.wait(timeout=8);await proxy_runner.cleanup();await runner.cleanup()

asyncio.run(main())
