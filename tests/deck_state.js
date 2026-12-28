// Test the actual embedded deck script with a small DOM/WebSocket double.
// This is a JS logic test, not a browser or camera hardware emulator.
const fs = require('fs');
const vm = require('vm');
const assert = require('assert');
const code = fs.readFileSync('deck/index.html','utf8').split('<script>')[1].split('</script>')[0];
const elements = new Map(), events = new Map(), intervals = [], sent = [], raf = [];
let now=1000,pads=[];
const storage=new Map([["gpmode","manual"]]);
function element(id){
  if (!elements.has(id)) elements.set(id,{
    style:{},dataset:{},value:'90',textContent:'',className:'',attrs:{},
    setAttribute(k,v){this.attrs[k]=String(v);},removeAttribute(k){delete this.attrs[k];},
    classList:{toggle(){},remove(){},contains(){return false;},add(){}},
    addEventListener(name,fn){this[name]=fn;},setPointerCapture(){},blur(){this.blurs=(this.blurs||0)+1;},appendChild(){},
  });
  return elements.get(id);
}
class WS {
  static OPEN=1;
  constructor(url){this.readyState=1; this.bufferedAmount=0; this.url=url; WS.last=this;}
  send(msg){sent.push(msg);}
  close(){this.readyState=3;this.onclose?.();}
}
const document={
  hidden:false,fullscreenElement:null,pointerLockElement:null,hasFocus:()=>true,getElementById:element,querySelectorAll:()=>[],
  querySelector:()=>null,addEventListener:(name,fn)=>events.set(name,fn),
  createElement:()=>element('temp'),body:{dataset:{},appendChild(){}},
  documentElement:{requestFullscreen(){document.fullscreenElement=this;events.get('fullscreenchange')?.();}},
  exitFullscreen(){document.fullscreenElement=null;events.get('fullscreenchange')?.();},
  exitPointerLock(){document.pointerLockElement=null;events.get('pointerlockchange')?.();}
};
const c = vm.createContext({
  console,document,WebSocket:WS,crypto:{getRandomValues:a=>a.fill(7)},location:{search:'?proxy=1&diag=1',protocol:'http:',host:'localhost'},
  URLSearchParams,URL,TextDecoder,AbortController,Uint8Array,Blob,performance:{now:()=>now},
  navigator:{getGamepads:()=>pads},localStorage:{getItem:k=>storage.get(k)??null,setItem:(k,v)=>storage.set(k,v),removeItem:k=>storage.delete(k)},
  fetch:()=>new Promise(()=>{}),requestAnimationFrame:fn=>raf.push(fn),
  setTimeout:()=>0,clearTimeout(){},setInterval:(fn,ms)=>{intervals.push({fn,ms});return 1},
  clearInterval(){},addEventListener:(name,fn)=>events.set(name,fn)
});
vm.runInContext(code,c);
assert(!storage.has("gpmode"),"old independent gamepad preference is removed");
WS.last.onopen(); WS.last.onmessage({data:'{link_up}'});
assert.equal(sent.length,0,'opening as spectator does not send STOP');
vm.runInContext('drive(1)',c);
const KEEPALIVE=vm.runInContext('KEEPALIVE_MS',c);
assert.equal(sent.length,0,'no drive with stale video');
vm.runInContext('videoState(true,"VIDEO LIVE"); drive(1)',c);
assert.deepEqual(JSON.parse(sent.at(-1)),{H:'t',N:122,D1:502,D2:0});
intervals.find(x=>x.ms===KEEPALIVE).fn();
assert.equal(JSON.parse(sent.at(-1)).N,121);
events.get('blur')();
assert.equal(JSON.parse(sent.at(-1)).N,100);
const count=sent.length;
intervals.find(x=>x.ms===KEEPALIVE).fn();
assert.equal(sent.length,count,'focus loss clears motion intent, no renewals');
vm.runInContext('videoState(true,"VIDEO LIVE"); drive(1)',c);
WS.last.close();
const after=sent.length;
vm.runInContext("connect()",c);WS.last.onopen();WS.last.onmessage({data:'{link_up}'});
intervals.find(x=>x.ms===KEEPALIVE).fn();
assert.equal(sent.length,after,'reconnect does not replay a held move');
vm.runInContext('videoState(true,"VIDEO LIVE"); drive(1); lastDecoded=0; openedAt=performance.now()-5000',c);
intervals.find(x=>x.ms===500).fn();
assert.equal(JSON.parse(sent.at(-1)).N,100,'stale decoded video stops motion');
console.log('Deck state: 6 checks passed');

// Exercise the optional viewer diagnostics without conflating complete MJPEG parts
// with successful decodes or rendering opportunities. JPEG decoding is mocked here.
const run = s => vm.runInContext(s,c);
run('const jpegTest = new Uint8Array([255,216,255,217]); displayFrame(jpegTest,videoEpoch); displayFrame(jpegTest,videoEpoch); feed.onload()');
assert.deepEqual(Array.from(run('[vd.rx,vd.decoded,vd.presented,vd.busy]')),[2,1,0,1]);
run('displayFrame(jpegTest,videoEpoch); feed.onload()');
raf.pop()();
assert.deepEqual(Array.from(run('[vd.decoded,vd.presented,vd.ages.reduce((a,b)=>a+b)]')),[2,1,1]);
run('displayFrame(new Uint8Array(4),videoEpoch); displayFrame(jpegTest,videoEpoch); feed.onerror()');
assert.deepEqual(Array.from(run('[vd.invalid,vd.errors,vd.rx]')),[1,1,5]);
run('displayFrame(jpegTest,videoEpoch); feed.onload(); ++videoEpoch');
raf.pop()();
run('displayFrame(jpegTest,videoEpoch); feed.onload(); document.hidden=true');
raf.pop()();
assert.equal(run('vd.presented'),1,'hidden and obsolete epochs do not count as presentation');

// The parser must rebuild identical pictures wherever the network splits the
// stream, including inside a header, its terminator or the JPEG markers.
{
  const jpeg = (n,fill) => Buffer.concat([Buffer.from([255,216]),Buffer.alloc(n,fill),Buffer.from([255,217])]);
  const mjpegPart = (body,seq) => Buffer.concat([Buffer.from('\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: '+
    body.length+(seq===undefined?'':'\r\nX-Frame-Sequence: '+seq)+'\r\n\r\n'),body]);
  const parse = chunks => {
    const parser = run('new MjpegParser()'), out = [];
    for (const x of chunks) parser.push(new Uint8Array(x), (bytes,seq) => out.push([Buffer.from(bytes),seq]));
    return out;
  };
  // Blank lines inside a picture are data, not the end of a header.
  const pictures = [[jpeg(40,1),7],[Buffer.concat([jpeg(3,2),Buffer.from('\r\n\r\n'),jpeg(3,2)]),8],[jpeg(0,0),undefined]];
  const blob = Buffer.concat(pictures.map(([body,seq]) => mjpegPart(body,seq)));
  const expected = pictures.map(([body,seq]) => [body,seq ?? null]);
  for (let i=0; i<=blob.length; i++) assert.deepEqual(parse([blob.subarray(0,i),blob.subarray(i)]),expected,'split at '+i);
  for (const size of [1,2,3,7,64]) {
    const chunks = [];
    for (let i=0; i<blob.length; i+=size) chunks.push(blob.subarray(i,i+size));
    assert.deepEqual(parse(chunks),expected,'chunks of '+size);
  }
  assert.deepEqual(parse([blob.subarray(0,-1)]),expected.slice(0,2),'an incomplete picture is not delivered');
  const max = run('MAX_FRAME'), head = run('MAX_HEAD');
  for (const text of ['Content-Length: 3','Content-Length: '+(max+1),'Content-Type: image/jpeg'])
    assert.throws(() => parse([Buffer.from(text+'\r\n\r\n')]),/invalid frame length/);
  const padded = n => Buffer.from('Content-Length: 4\r\nX: '.padEnd(n,'x')+'\r\n\r\n');
  assert.equal(parse([padded(head),jpeg(0,0)]).length,1,'longest accepted header');
  assert.throws(() => parse([padded(head+1)]),/video header limit/);
}
console.log('MJPEG parser: every split point, several pictures per chunk and size limits checked');

// Sequence gaps count pictures lost before the tab, separately from busy drops.
document.hidden=false;
run('imageBusy=false; vd.seq=null; vd.missed=0; vd.busy=0');
for (const seq of [10,11,14,15]) run('displayFrame(jpegTest,videoEpoch,'+seq+')');
assert.deepEqual(Array.from(run('[vd.seq,vd.missed,vd.busy]')),[15,2,3]);
run('displayFrame(jpegTest,videoEpoch,2); displayFrame(jpegTest,videoEpoch,3)');
assert.deepEqual(Array.from(run('[vd.seq,vd.missed]')),[3,2],'a camera restart is not a loss');
run('displayFrame(jpegTest,videoEpoch); displayFrame(jpegTest,videoEpoch,9)');
assert.equal(run('vd.missed'),2,'unnumbered pictures are not compared');
run('setDiagnostics(false); displayFrame(jpegTest,videoEpoch,50); setDiagnostics(true); displayFrame(jpegTest,videoEpoch,60)');
assert.equal(run('vd.missed'),2,'pictures while the panel was closed are not losses');
run('diagPrevious={last_sent_seq:61}; viewerSample()');
assert.match(element('diagMore').textContent,/Last picture #60 · camera sent #61\nLost before viewer 2 · busy drops/);
run('feed.onload(); diagPrevious=null; document.hidden=true');
console.log('Frame sequence: gaps, restart, missing numbers and closed panel checked');

console.log('Viewer counters: receive, busy, invalid, decode error, coalescing, hidden and stale epoch checked');

// Exercise the deployed body-demand mapper, not a second track mixer.
const demand=(x,y)=>JSON.parse(run(`JSON.stringify(driveDemand(radialStick(${x},${y})))`));
for(const [x,y] of [[0,0],[.35,0],[.24,.24],[.351,0],['NaN',1],[0,'Infinity']])
  assert.deepEqual(demand(x,y),[0,0]);
assert.deepEqual(demand(0,-1),[1000,0]);
assert.deepEqual(demand(0,1),[-1000,0]);
assert.deepEqual(demand(1,0),[0,1000]);
assert.deepEqual(demand(-1,0),[0,-1000]);
assert.deepEqual(demand(1,-1),[707,707]);
assert.deepEqual(demand(-1,-1),[707,-707]);
assert.deepEqual(demand(1,1),[-707,707]);
assert.deepEqual(demand(-1,1),[-707,-707]);
for(let i=36;i<=100;i++) assert(demand(0,-i/100)[0] >= demand(0,-(i-1)/100)[0]);
const radius=.8,maxPWM=Math.round((radius-.35)/(1-.35)*255);
let before=demand(0,-radius);
for(let angle=.002;angle<=Math.PI/4;angle+=.002){
  const x=radius*Math.sin(angle),y=-radius*Math.cos(angle),pair=demand(x,y);
  assert(pair[0]<=before[0]+1 && pair[1]>=before[1]-1);
  assert(Math.abs(Math.hypot(...pair)-Math.hypot(...before))<=2);
  assert.deepEqual(demand(-x,y),[pair[0],-pair[1]||0]);
  assert.deepEqual(demand(-x,-y),pair.map(v=>-v||0));
  before=pair;
}
console.log("Arcade intent: radial dead zone, bounded signed direction, symmetry and continuous turn");
// Real page functions and event handlers; no external controller or hardware.
document.hidden=false;run('videoState(true,"LIVE");halt();selectProfile("keyboard",true)');
const last=()=>JSON.parse(sent.at(-1));
const driveNeutral=()=>assert.deepEqual(last(),{N:122,D1:0,D2:0});
const look=(pan,tilt)=>assert.deepEqual(last(),{N:123,D1:pan,D2:tilt});
const key=(name,code,up=false,repeat=false,extra={})=>{
  let prevented=false;
  events.get(up?"keyup":"keydown")({key:name,code,repeat,...extra,preventDefault(){prevented=true;}});
  return prevented;
};
const wheel=(dy)=>{let prevented=false;events.get('wheel')({deltaY:dy,preventDefault(){prevented=true;}});return prevented;};
const tick=ms=>{now+=ms;run('cameraTick()');};
function poll(ms=150){now+=ms;run('gpPoll()');}
function expectNoSend(fn){const n=sent.length;fn();assert.equal(sent.length,n);}
const turnTimer=intervals.find(x=>x.fn.name==="keyboardTurnTick");
assert(turnTimer && turnTimer.ms===50,"virtual steering is serviced by a bounded UI timer");
const turnTick=ms=>{now+=ms;turnTimer.fn();};
assert.equal(element("speedGauge").attrs["aria-valuenow"],"50");
assert.equal(wheel(-1),false);assert.equal(run("selectedCap"),50);
key("w","KeyW");assert.deepEqual(last(),{H:"t",N:122,D1:502,D2:0});
key("a","KeyA");assert.deepEqual(last(),{H:"t",N:122,D1:502,D2:-17});
const keyVector=run('readKeyboardSnapshot()');
assert.equal(keyVector.forward,1);assert.equal(keyVector.turn,-1);assert.equal(keyVector.steering,true);
expectNoSend(()=>turnTick(149));turnTick(1);
assert(last().D2<-17 && last().D2>-159);
assert.equal(run(`demandPWM(${last().D1},${last().D2})`),128);
turnTick(150);assert.deepEqual(last(),{H:"t",N:122,D1:476,D2:-159});
expectNoSend(()=>turnTick(1000)); // saturated virtual axis does not spam
key("+","Equal");assert.equal(run("selectedCap"),60);assert.equal(run(`demandPWM(${last().D1},${last().D2})`),153);
// Releasing just the turn key is immediate straight motion, no virtual decay.
key("a","KeyA",true);assert.deepEqual(last(),{H:"t",N:122,D1:600,D2:0});
key("w","KeyW",true);driveNeutral();
expectNoSend(()=>turnTick(1000));
key("w","KeyW");key(" ","Space");assert.equal(last().N,100);expectNoSend(()=>key("w","KeyW",false,true));key("w","KeyW");key("s","KeyS");driveNeutral();
key("w","KeyW",true);key("s","KeyS",true);run('halt()');
// At full virtual deflection all 16 held-key combinations agree with the
// existing discrete compatibility mapping. Opposite directions cancel the
// corresponding axis; left turns the nose left in forward and in reverse.
const dirs=[[6,2,8],[3,9,4],[5,1,7]];
for(let mask=0;mask<16;mask++){
  const held=["N","S","W","E"].filter((_,i)=>mask&(1<<i));
  run(`inputSources.keyboard.driveKeys=new Set(${JSON.stringify(held)})`);
  const sample=run("readKeyboardSnapshot()");
  const f=Number(!!(mask&1))-Number(!!(mask&2));
  const t=Number(!!(mask&8))-Number(!!(mask&4));
  assert.equal(sample.forward,f);assert.equal(sample.turn,t);
  assert.deepEqual(Array.from(run("keyboardDemand(readKeyboardSnapshot(),1,128)")),
    Array.from(run(`directionDemand(${dirs[f+1][t+1]},128)`)));
  // The gamepad agrees on the side, too.
  const pad=JSON.parse(run(`JSON.stringify(driveDemand(straightStick(radialStick(${t},${-f}))))`));
  const keys=Array.from(run("keyboardDemand(readKeyboardSnapshot(),1,128)"));
  assert.deepEqual(pad.map(Math.sign),keys.map(Math.sign));
}
run('clearKeyboardDrive();selectedCap=50;renderSpeed()');
// Pivot rises in the requested virtual axis; duplicate OS repeat does not
// restart it or send a command, and delayed timers produce just one latest target.
key("a","KeyA");assert.deepEqual(last(),{H:"t",N:122,D1:0,D2:-50});
expectNoSend(()=>key("a","KeyA",false,true));
expectNoSend(()=>turnTick(50));turnTick(100);assert(last().D1===0 && last().D2<-50 && last().D2>-502);
const lateStart=sent.length;turnTick(400);assert.equal(sent.length,lateStart+1);
assert.deepEqual(last(),{H:"t",N:122,D1:0,D2:-502});
// Opposing A/D cancel immediately; release one while the other is held
// starts only the new direction, without carrying the previous magnitude.
key("d","KeyD");driveNeutral();
expectNoSend(()=>turnTick(300));
key("a","KeyA",true);assert.deepEqual(last(),{H:"t",N:122,D1:0,D2:50});
key("d","KeyD",true);driveNeutral();expectNoSend(()=>turnTick(500));
// W/S is immediate even while A/D progresses. Reverse diagonals turn
// the nose to the same side and never exceed the established cap.
key("s","KeyS");assert.deepEqual(last(),{H:"t",N:122,D1:-502,D2:0});
key("a","KeyA");assert.deepEqual(last(),{H:"t",N:122,D1:-502,D2:-17});
turnTick(300);assert.deepEqual(last(),{H:"t",N:122,D1:-476,D2:-159});
key("s","KeyS",true);assert.deepEqual(last(),{H:"t",N:122,D1:0,D2:-502}); // same turn, now on the spot
key("a","KeyA",true);driveNeutral();
// Opt-in G belongs only to a truly straight held-key intent. Both opposite
// steering keys still represent deliberate steering, not explicit straight.
element("gyroAssist").checked=true;element("gyroAssist").onchange();
key("w","KeyW");assert.equal(last().G,1);
key("d","KeyD");assert(!("G" in last()));assert(last().D2>0);
key("a","KeyA");assert.deepEqual(last(),{H:"t",N:122,D1:502,D2:0});
key("d","KeyD",true);assert(last().D2<0 && Math.abs(last().D2)<159 && !("G" in last()));
key("a","KeyA",true);assert.equal(last().G,1);
key("w","KeyW",true);driveNeutral();
element("gyroAssist").checked=false;element("gyroAssist").onchange();
// Never issue commands or swallow native keyboard shortcuts/IME events.
for(const [name,code,modifier] of [["w","KeyW","ctrlKey"],["s","KeyS","metaKey"],
                                    ["d","KeyD","altKey"],["a","KeyA","isComposing"]]){
  expectNoSend(()=>assert.equal(key(name,code,false,false,{[modifier]:true}),false));
  expectNoSend(()=>assert.equal(key(name,code,true,false,{[modifier]:true}),false));
}
key("w","KeyW");key("d","KeyD");assert.equal(last().N,122);
assert.equal(key("Control","ControlLeft",false,false,{ctrlKey:true}),false);
driveNeutral();expectNoSend(()=>turnTick(500));
expectNoSend(()=>key("w","KeyW",false,true)); // held before shortcut cannot restart
key("Control","ControlLeft",true);
expectNoSend(()=>key("d","KeyD",false,true));
key("w","KeyW",true);key("d","KeyD",true);
// Shortcuts, edited fields and the gyro option are not a STOP for an explicitly
// selected robot mode. Space is. The option also gives keyboard focus back.
run('modeClick(1)');assert.equal(last().N,101);
for(const [name,code,flag] of [["Control","ControlLeft","ctrlKey"],["Alt","AltLeft","altKey"],["Meta","MetaLeft","metaKey"]]){
  expectNoSend(()=>{key(name,code,false,false,{[flag]:true});key(name,code,true);});
}
const field={tagName:"INPUT"};
expectNoSend(()=>{document.activeElement=field;events.get("focusin")({target:field});document.activeElement=null;});
const blurs=element("gyroAssist").blurs||0;
expectNoSend(()=>element("gyroAssist").onchange());
assert.equal(element("gyroAssist").blurs,blurs+1);
assert(run('pilotIntent&&automaticPilot'));
key(" ","Space");assert.equal(last().N,100);assert(!run('pilotIntent'));
// Entering an editable element cancels existing motion/turn and pending keys.
key("w","KeyW");key("a","KeyA");
const input={tagName:"INPUT"};
document.activeElement=input;events.get("focusin")({target:input});
driveNeutral();expectNoSend(()=>turnTick(500));
expectNoSend(()=>assert.equal(key("w","KeyW",false,false,{target:input}),false));
document.activeElement=null;
expectNoSend(()=>key("a","KeyA",false,true)); // focus restoration is not a new press
key("w","KeyW",true);key("a","KeyA",true);
key("w","KeyW");key("a","KeyA");events.get("blur")();
assert.equal(last().N,100);expectNoSend(()=>turnTick(500));
expectNoSend(()=>key("a","KeyA",false,true));
key("w","KeyW",true);key("a","KeyA",true);
key("w","KeyW");key("d","KeyD");document.hidden=true;events.get("visibilitychange")();
assert.equal(last().N,100);expectNoSend(()=>turnTick(500));document.hidden=false;
expectNoSend(()=>key("d","KeyD",false,true));
key("w","KeyW",true);key("d","KeyD",true);
key("a","KeyA");assert.deepEqual(last(),{H:"t",N:122,D1:0,D2:-50}); // fresh press
key("a","KeyA",true);driveNeutral();
// A held key pressed at a zero cap is not deferred until cap is raised.
run('selectedCap=0;renderSpeed()');expectNoSend(()=>key("d","KeyD"));
expectNoSend(()=>key("+","Equal"));expectNoSend(()=>turnTick(500));
assert.equal(run('inputSources.keyboard.driveKeys.size'),0);
key("d","KeyD",true);
key("d","KeyD");assert(last().N===122 && last().D2>0);key("d","KeyD",true);driveNeutral();
console.log("Virtual WASD: paced turn growth, immediate release, all key combinations, gyro and modifier/focus gates");
run("selectedCap=60;renderSpeed();centerCamera()");assert.deepEqual(last(),{H:"t",N:5,D1:3,D2:90});
expectNoSend(()=>{key("ArrowUp","ArrowUp");tick(150);key("ArrowUp","ArrowUp",true);});
document.documentElement.requestFullscreen();
element("feed").requestPointerLock=()=>{document.pointerLockElement=element("feed");events.get("pointerlockchange")();};
element("feed").onclick();
assert.equal(run("locked()"),true);
assert.equal(wheel(-1),true);assert.equal(run("selectedCap"),70);assert.equal(element("speedFill").style.height,"30%");
key("ArrowUp","ArrowUp");tick(150);look(0,-1);
assert.equal(run("tiltKnown"),false);
assert.equal(element("panLeft").attrs.opacity,"0");assert.equal(element("panRight").attrs.opacity,"0"); // tilt has no indicator
key("ArrowUp","ArrowUp",true);look(0,0); // immediate all-axis release
expectNoSend(()=>tick(150));assert.equal(run("tiltKnown"),false);
run('centerCamera()');
element("feed").mousemove({movementX:3,movementY:0});tick(150);look(-1,0);
assert.equal(element("panLeft").attrs.opacity,"0");assert.equal(element("panRight").attrs.opacity,"1");
assert.deepEqual(Array.from(run('[panKnown,tiltKnown]')),[false,true]); // tilt still goes to Center
run('centerCamera()');assert.deepEqual(last(),{H:"t",N:5,D1:3,D2:90});
element("feed").mousemove({movementX:900,movementY:0});tick(150);look(-1,0);
tick(200);look(0,0);expectNoSend(()=>tick(150));
// One pixel does not establish movement; small repeated signed events do.
// A sustained diagonal is one two-axis direction per existing tick, never
// a sequence of browser-computed N5 waypoints or a magnitude-based speed.
run('centerCamera()');
element("feed").mousemove({movementX:1,movementY:-1});expectNoSend(()=>tick(150));
for(let i=0;i<4;i++){
  const start=sent.length;element("feed").mousemove({movementX:1,movementY:-1});tick(150);
  assert.deepEqual(sent.slice(start).map(JSON.parse),[{N:123,D1:-1,D2:-1}]);
}
tick(150);look(0,0);expectNoSend(()=>tick(150));
run('centerCamera()');element("feed").mousemove({movementX:3,movementY:0});tick(0);look(-1,0);
tick(150);look(-1,0); // periodic renewal within the short input window
element("feed").mousemove({movementX:-2,movementY:0});tick(150);look(1,0);
run('centerCamera()');element("feed").mousemove({movementX:1,movementY:0});
run('centerCamera()');element("feed").mousemove({movementX:1,movementY:0});expectNoSend(()=>tick(150));
// The planner, not a guessed browser heading, enforces physical limits.
run('setServo("tilt",108)');element("feed").mousemove({movementX:0,movementY:3});tick(150);look(0,1);
element("feed").mousemove({movementX:0,movementY:3});tick(150);look(0,1);
assert(!run('tiltKnown'));
// Desktop arrow and mouse sources combine without affecting WASD.
run('centerCamera()');key("ArrowLeft","ArrowLeft");
const desktopStart=sent.length;element("feed").mousemove({movementX:25,movementY:-25});tick(150);
assert.deepEqual(sent.slice(desktopStart).map(JSON.parse),[{N:123,D1:1,D2:-1}]);
assert.equal(run('readKeyboardSnapshot().forward'),0);
assert.equal(run('readKeyboardSnapshot().turn'),0);
key("w","KeyW");key("w","KeyW",true);driveNeutral();assert(run('cameraActive()'));
key("ArrowLeft","ArrowLeft",true);tick(150);look(0,0);
// Camera-only focus loss cancels direction and capture without a motor request.
key("ArrowDown","ArrowDown");tick(150);look(0,1);document.exitPointerLock();
assert.equal(last().N,100);assert(!run('cameraActive()'));
element("feed").onclick();assert(run('locked()'));
key("ArrowDown","ArrowDown");tick(150);look(0,1);events.get("blur")();
assert.equal(last().N,100);assert.equal(run("locked()"),false);
expectNoSend(()=>key("w","KeyW",false,true));
expectNoSend(()=>{key("ArrowDown","ArrowDown");tick(150);});
document.exitFullscreen();run('selectProfile("touch")');
expectNoSend(()=>key("w","KeyW"));
run('setServo("tilt",1)');assert.equal(last().D2,30);
run('setServo("tilt",180)');assert.equal(last().D2,110);
expectNoSend(()=>{element("pan").oninput({target:{value:"42"}});element("pan").oninput({target:{value:"45"}});});
tick(150);assert.equal(last().D2,135);
element("pan").oninput({target:{value:"20"}});events.get("blur")();expectNoSend(()=>tick(150));
run('selectProfile("keyboard");selectedCap=10;renderSpeed()');key("w","KeyW");key("-","Minus");driveNeutral();
expectNoSend(()=>key("+","Equal"));
run('selectProfile("gamepad")');
const gp={index:0,id:"Synthetic DS4",connected:true,mapping:"standard",axes:[0,-1,0,0],buttons:Array.from({length:17},()=>({pressed:false}))};
// A snapshot is independent of the mutable browser Gamepad object. Test the
// normalized radial direction and strength without issuing any commands.
c.padFixture=gp;
const sampled=run('readPadSnapshot(padFixture)');gp.axes[1]=0;gp.buttons[2].pressed=true;
assert.equal(sampled.axes[1],-1);assert.equal(sampled.buttons[2],false);
gp.axes[1]=-1;gp.buttons[2].pressed=false;
const diag=run('radialStick(1,-1)');assert.equal(diag.strength,1);
assert(Math.abs(Math.hypot(diag.x,diag.y)-1)<1e-12);
assert.equal(run('radialStick(.24,.24).strength'),0);
assert(run('radialStick(.3,.3).strength')>0);
assert(!fs.readFileSync('deck/index.html','utf8').includes('id="gpmode"'),"only Arcade gamepad UI remains");
// Check the previous discrete direction and cap convention (track math now
// lives in the C++ test). Left turns the nose left in reverse, too.
assert.deepEqual(Array.from(run('directionDemand(6,128)')),[-476,-159]);
assert.deepEqual(Array.from(run('directionDemand(8,128)')),[-476,159]);
assert.deepEqual(JSON.parse(run('JSON.stringify(stickLook(.9,.01))')),{pan:-1,tilt:0});
assert.deepEqual(JSON.parse(run('JSON.stringify(stickLook(.3,-.3))')),{pan:-1,tilt:-1});
pads=[gp];expectNoSend(()=>poll()); // held stick on connect is not armed
// Both paired-axis radial neutral checks agree with the movement mapper.
gp.axes=[.3,-.3,0,0];expectNoSend(()=>poll());assert.equal(run('padNeedsNeutral'),true);
gp.axes=[0,0,.3,.3];expectNoSend(()=>poll());assert.equal(run('padNeedsNeutral'),true);
gp.axes=[0,0,0,0];gp.buttons[2].pressed=true;expectNoSend(()=>poll()); // even a held button blocks arm
gp.buttons[2].pressed=false;poll();gp.axes[1]=-.675;poll();
assert.deepEqual(last(),{H:"t",N:122,D1:500,D2:0});
assert.equal(element("speedGauge").attrs["aria-valuenow"],"50");
gp.buttons[3].pressed=true;poll();assert.equal(last().N,100);
gp.buttons[3].pressed=false;expectNoSend(()=>poll()); // held directional stick cannot restart after STOP
gp.axes=[0,0,0,0];poll();gp.axes[1]=-.675;poll();assert.equal(last().N,122);
expectNoSend(()=>{key("w","KeyW");key("+","Equal");wheel(-1);});
gp.axes=[0,0,0,0];poll();driveNeutral();assert.equal(element("speedGauge").attrs["aria-valuenow"],"0");
// A gradual intended turn changes normalized body demand, not camera,
// and retains the 150 ms analog throttle.
gp.axes=[0,-.8,0,0];poll();
assert.equal(last().N,122);assert.equal(last().D2,0);
assert(Math.abs(run(`demandPWM(${last().D1},${last().D2})`)-maxPWM)<=1);
// A slightly tilted stick still means straight; steering then starts gently.
gp.axes=[.05,-.8,0,0];expectNoSend(()=>poll(150));
assert.equal(last().D2,0);
gp.axes=[.16,-.8,0,0];poll();assert(last().D2>0&&last().D2<demand(.16,-.8)[1]/2);
const gentle=last().D2;
gp.axes=[.24,-.8,0,0];expectNoSend(()=>poll(50)); // still paced
poll(100);assert(last().D2>gentle);
expectNoSend(()=>poll(150)); // steady target coalesces
{
  const bend=(degrees,back=1)=>JSON.parse(run(`JSON.stringify(straightStick({x:${Math.sin(degrees*Math.PI/180)},y:${-back*Math.cos(degrees*Math.PI/180)},strength:1}))`));
  for(const back of [1,-1])for(const side of [1,-1]){
    let previous=0;
    for(let d=0;d<=90;d++){
      const m=bend(side*d,back),turn=side*m.x;
      assert(turn>=previous-1e-9&&turn-previous<.04); // no jump at the edge
      assert(Math.abs(Math.hypot(m.x,m.y)-1)<1e-9);
      if(d<10)assert.equal(m.x,0);
      if(d>=45)assert(Math.abs(turn-Math.sin(d*Math.PI/180))<1e-9);
      if(d<90)assert.equal(Math.sign(m.y),-back);
      previous=turn;
    }
  }
  assert.deepEqual(JSON.parse(run('JSON.stringify(straightStick({x:0,y:0,strength:0}))')),{x:0,y:0,strength:0});
}
gp.axes=[0,0,0,0];poll(1);driveNeutral(); // neutral bypasses throttle
// Full diagonal sends a bounded radial body vector; actual track mixing is
// checked in the production UNO C++ mixer test.
gp.axes=[1,-1,0,0];poll();assert.deepEqual(last(),{H:"t",N:122,D1:707,D2:707});
assert.equal(element("speedGauge").attrs["aria-valuenow"],"100");
gp.axes=[0,0,0,0];poll();driveNeutral();
run('centerCamera()');poll();gp.axes[2]=.39;poll();tick(150);look(-1,0);
run('centerCamera()');gp.axes=[0,0,0,0];poll();gp.axes[2]=1;poll();tick(150);look(-1,0);
// Radial dead zone and eight-way fixed-sign camera direction, independent
// of stick magnitude. Neutral pair does not send an idle heartbeat.
run('centerCamera()');gp.axes=[0,0,0,0];poll();gp.axes=[0,0,.24,-.24];poll();expectNoSend(()=>tick(150));
let lookStart=sent.length;gp.axes=[0,0,.3,-.3];poll();tick(150);
assert.deepEqual(sent.slice(lookStart).map(JSON.parse),[{N:123,D1:-1,D2:-1}]);
lookStart=sent.length;gp.axes=[0,0,.9,-.9];poll();tick(150);
assert.deepEqual(sent.slice(lookStart).map(JSON.parse),[{N:123,D1:-1,D2:-1}]);
// STOP/neutral gate does not retain a stale camera snapshot while rearming.
run('halt(true)');assert.equal(last().N,100);expectNoSend(()=>tick(150));
gp.axes=[0,0,0,0];poll();expectNoSend(()=>tick(150));
// Drive and camera can be held, renewed and released independently.
gp.axes=[0,-1,0,-1];poll();assert.deepEqual(last(),{H:"t",N:122,D1:1000,D2:0});
tick(150);look(0,-1);
gp.axes=[0,0,0,-.8];poll();driveNeutral();assert(run('cameraActive()'));
tick(150);look(0,-1);
gp.axes=[0,-1,0,0];poll();look(0,0);assert(run('pilotIntent'));
expectNoSend(()=>tick(150));
gp.axes=[0,0,0,-1];poll();driveNeutral();tick(150);look(0,-1);
// An ordinary missing new gamepad sample releases camera, no replay until
// a new current sample comes in from the actual poll.
tick(350);look(0,0);expectNoSend(()=>tick(150));poll();tick(150);look(0,-1);
// Camera-only loss of the physical pad must trigger global STOP.
events.get("gamepaddisconnected")({gamepad:gp});pads=[];assert.equal(last().N,100);
assert.equal(element("speedGauge").attrs["aria-valuenow"],"0");
pads=[gp];expectNoSend(()=>poll());gp.mapping="";gp.axes=[0,0,0,0];expectNoSend(()=>poll());
gp.mapping="standard";poll();poll();gp.axes[1]=-1;poll();assert.equal(last().N,122);
run('selectProfile("keyboard")');assert.equal(last().N,100);expectNoSend(()=>poll());
assert.equal(run('ageP95({bins:[0,0,0,0,0,0]},{bins:[0,3,7,0,0,0]})'),"≤67 ms");
assert.equal(run('deviceDelta({sample_us:2000,captured:4},{sample_us:1000,captured:1},"captured")'),"—");
console.log("Cockpit profiles, speed cap, pointer capture, camera directional renewals and neutral, DS4 gates and diagnostic resets passed");

// Explicit per-command heading request. Default off and never inferred from
// independent equal track targets. Enabling/disabling stops an active drive.
assert.equal(run("gyroAssistEnabled"),false);
run('selectedCap=50;drive(1)');
assert(!("G" in last()));
element("gyroAssist").checked=true;element("gyroAssist").onchange();
assert.equal(last().N,100);
assert.equal(run("pilotIntent"),false);
run('drive(1)');assert.deepEqual(last(),{H:"t",N:122,D1:502,D2:0,G:1});
run('drive(2)');assert.equal(last().G,1);assert.equal(last().D1,-502);
run('drive(3)');assert(!("G" in last()));
run('drive(5)');assert(!("G" in last()));
run('drive(9)');driveNeutral();
run('selectProfile("touch");drive(1)');assert.equal(last().G,1);
run('selectProfile("gamepad")');
gp.axes=[0,0,0,0];poll();gp.axes=[0,-1,0,0];poll();
assert.equal(last().G,1);assert.equal(last().D1,1000);
// Near-upright keeps assistance; a sub-PWM steering component beyond that
// zone cancels it. The assist bit is part of the target key; do not infer
// intent from equal rounded outputs.
gp.axes=[.1,-1,0,0];expectNoSend(()=>poll(150));
gp.axes=[Math.tan(10.001*Math.PI/180),-1,0,0];poll();
assert.deepEqual(last(),{H:"t",N:122,D1:1000,D2:0});
gp.axes=[0,-1,0,0];poll();assert.equal(last().G,1);
gp.axes=[.25,-1,0,0];poll();assert(!("G" in last()));assert(last().D2>0);
gp.axes=[0,1,0,0];poll();assert.equal(last().G,1);assert.equal(last().D1,-1000);
gp.axes=[1,0,0,0];poll();assert(!("G" in last()));
gp.axes=[0,0,0,0];poll();gp.axes=[0,-1,0,-1];poll();
assert.deepEqual(last(),{H:"t",N:122,D1:1000,D2:0,G:1});
element("gyroAssist").checked=false;element("gyroAssist").onchange();
assert.equal(last().N,100);
expectNoSend(()=>poll()); // held sticks must be released again
run('selectProfile("keyboard");drive(1)');assert(!("G" in last()));
run('halt()');
console.log("Optional heading assist only on deliberate straight directional commands");

// The second tab's refusal never starts video, sends STOP or retries on its
// own. Explicit Retry creates a fresh transport for the same document SID.
run("disconnectSession()");const blocked=sent.length;
run("wantsSession=true;connect()");const refused=WS.last;
assert.match(refused.url,/sid=[0-9a-f]{32}$/);
refused.onopen();assert.equal(run("wsUp"),false);
refused.onmessage({data:"{session_busy}"});
assert.equal(run("wantsSession"),false);assert.equal(run("wsUp"),false);
assert.equal(run("videoAbort"),null);assert.equal(sent.length,blocked);
element("sessionBtn").onclick();assert.notEqual(WS.last,refused);
WS.last.onopen();WS.last.onmessage({data:"{link_up}"});
assert.equal(run("wsUp"),true);assert.equal(run("videoFresh"),false);
assert.equal(sent.length,blocked,"new session does not replay a drive");
console.log("Session refusal, explicit retry, video and command gating passed");

run("disconnectSession();wantsSession=true;connect()");
WS.last.onopen();WS.last.close();
assert.equal(run("wantsSession"),false,"an unconfirmed handshake cannot repeatedly attempt takeover");
assert.equal(run("wsUp"),false);
console.log("Unconfirmed handshake remains disconnected until explicit retry");

// Ordinary dispatcher outcomes are distinct from link ownership. A
// read-only poll hitting the bounded UART queue must not cancel movement.
element("sessionBtn").onclick();WS.last.onopen();WS.last.onmessage({data:"{link_up}"});
run('videoState(true,"LIVE");drive(1)');
assert.equal(last().N,122);
const outcome=(status,N,ticket=0,replaced=0)=>WS.last.onmessage({data:JSON.stringify({dispatch:status,N,ticket,replaced})});
outcome("accepted",122,41);
expectNoSend(()=>outcome("busy",21));
assert.equal(run("pilotIntent"),true);
run('setServo("pan",100)');
outcome("accepted",5,42);
outcome("expired",5,42);
assert.equal(run("panKnown"),false);
assert.equal(run("pilotIntent"),true);
run('sendCameraIntent(1,0)');look(1,0);outcome("accepted",123,43);
outcome("expired",123,43);look(0,0);assert(run('pilotIntent')&&!run('cameraActive()'));
assert(run('padCameraNeedsNeutral'));
outcome("busy",122);
assert.equal(last().N,100);
assert.equal(run("pilotIntent"),false);
run('drive(1)');
outcome("accepted",122,43);
outcome("cancelled",122,41); // older target was cancelled, not current intent
assert.equal(run("pilotIntent"),true);
run('halt(true)');
assert.equal(last().N,100);
outcome("busy",100); // failed explicit STOP: close rather than repeating
assert.equal(run("wsUp"),false);
assert.equal(run("wantsSession"),false);
element("sessionBtn").onclick();WS.last.onopen();WS.last.onmessage({data:"{link_up}"});
run('videoState(true,"LIVE");drive(1)');
WS.last.bufferedAmount=1100;
expectNoSend(()=>run("halt(true)")); // no silent STOP drop; the admitted link closes
assert.equal(run("wsUp"),false);
assert.equal(run("wantsSession"),false);
console.log("Dispatcher statuses distinguish query backpressure, stale camera targets and motion; unconfirmed STOP closes session");

// Intermediate virtual-turn submission can also hit WS backpressure. In
// that case STOP uses the existing link-revocation fallback, and a fresh
// connection cannot silently resume the old held turn.
element("sessionBtn").onclick();WS.last.onopen();WS.last.onmessage({data:"{link_up}"});
run('videoState(true,"LIVE");selectProfile("keyboard")');
key("d","KeyD");assert(last().N===122 && last().D2>0);
WS.last.bufferedAmount=1100;
expectNoSend(()=>turnTick(150));assert(!run("wsUp")&&!run("wantsSession"));
assert.equal(run("inputSources.keyboard.driveKeys.size"),0);
element("sessionBtn").onclick();WS.last.onopen();WS.last.onmessage({data:"{link_up}"});
run('videoState(true,"LIVE")');
expectNoSend(()=>turnTick(500));expectNoSend(()=>key("d","KeyD",false,true));
key("d","KeyD",true);
console.log("Failed virtual-turn update revokes session; reconnect has no held input replay");

// Local intent transitions only: no external socket or controller. The
// submission function's return value alone must not forget an earlier intent.
const reviewFailures=[];
function regression(name,fn){
  try{fn();console.log(name+" passed");}
  catch(e){reviewFailures.push(name+": "+e.message);}
}
function freshReviewSession(){
  run("disconnectSession();wantsSession=true;connect()");
  WS.last.onopen();WS.last.onmessage({data:"{link_up}"});
  run('videoState(true,"LIVE")');
}
regression("Unsubmitted replacement of an existing intent",()=>{
  freshReviewSession();
  const result=run(`(()=>{
    const submit=send,stop=sendStop;
    let stopped=0;
    try{
      send=()=>true;
      beginPilot({N:122,D1:200,D2:0});
      send=()=>false;
      sendStop=()=>{++stopped;return true;};
      const replacement=beginPilot({N:122,D1:200,D2:0});
      releaseDrive();
      return [replacement,stopped,pilotIntent];
    }finally{
      send=submit;sendStop=stop;resetIntent();
    }
  })()`);
  assert.deepEqual(Array.from(result),[false,1,false]);
});
regression("Neutral pad preserves an explicitly selected mode",()=>{
  freshReviewSession();
  run('selectProfile("gamepad")');
  gp.mapping="standard";gp.axes=[0,0,0,0];gp.buttons.forEach(b=>b.pressed=false);
  pads=[gp];poll();poll();
  for(const mode of [1,2,3]){
    run('halt()');
    run('modeClick('+mode+')');assert.equal(last().N,101);
    expectNoSend(()=>{poll();poll();});
    assert.equal(run("pilotIntent"),true);
    intervals.find(x=>x.ms===KEEPALIVE).fn();assert.equal(last().N,121);
    gp.buttons[3].pressed=true;poll();assert.equal(last().N,100);
    gp.buttons[3].pressed=false;poll();poll();
  }
  // STOP is also available before the manual neutral gate re-arms.
  run('modeClick(2)');
  gp.buttons[3].pressed=true;poll();assert.equal(last().N,100);
  gp.buttons[3].pressed=false;poll();poll();
  // Taking over a ready mode with the stick creates ordinary manual intent;
  // releasing that stick must still issue STOP.
  run('modeClick(1)');poll();poll();
  gp.axes[1]=-1;poll();assert.equal(last().N,122);
  assert(!run("automaticPilot"));
  gp.axes[1]=0;poll();driveNeutral();
  // Explicit mode release is still global STOP, not a directional neutral.
  run('modeClick(1);releaseDrive()');assert.equal(last().N,100);
  assert(!run("automaticPilot")&&!run("pilotIntent"));
  // A held STOP on a new explicit mode must still stop it before re-arming.
  gp.buttons[3].pressed=true;poll();run('modeClick(2)');
  const before=sent.length;poll();assert.equal(sent.length,before+1);
  assert.equal(last().N,100);assert(!run("pilotIntent"));
  gp.buttons[3].pressed=false;poll();
});
assert.deepEqual(reviewFailures,[],"Main review regressions");
run("disconnectSession()");

// A fresh video image must not make an old control RX sample look live.
run('wsUp=true; videoFresh=true; diagPrevious={network:{rx_age_ms:3000,accept_age_ms:321,reject_age_ms:-1,accepted:3,rejected:1,depth:2,high_water:4,sent:9,dropped_full:2,rx:11}};viewerSample()');
assert.equal(element("diagLink").textContent,"Control stale");
assert.match(element("diagMore").textContent,/Command acceptance 3 · rejected 1/);
run('diagPrevious.network.rx_age_ms=100;viewerSample()');
assert.equal(element("diagLink").textContent,"Control live");
console.log("Independent control liveness and acceptance metrics rendered");

// Isolated review regressions: simulated browser inputs and protocol messages;
// no actual device, transport or hardware involved.
function reviewCheck(name, check) {
  try {
    freshReviewSession();
    run('halt();selectProfile("keyboard");videoState(true,"LIVE")');
    check();
    console.log("Review regression: "+name+" passed");
  } catch(e) {
    console.error("Review regression: "+name+" FAILED: "+e.message);
    process.exitCode=1;
  }
}
reviewCheck("camera status preserves drive release and STOP",()=>{
  run('selectProfile("gamepad")');
  pads=[gp];gp.axes=[0,0,0,0];gp.buttons.forEach(b=>b.pressed=false);poll();
  gp.axes=[0,-.8,0,-.8];poll();tick(150);look(0,-1);
  outcome("accepted",123,100);outcome("expired",123,100);look(0,0);
  assert(run('pilotIntent'));
  // The held right stick is not allowed to restart the camera, but the
  // ordinary left-stick release and STOP button must remain usable.
  gp.axes=[0,0,0,-.8];poll();driveNeutral();
  assert(!run('pilotIntent'));expectNoSend(()=>tick(150));
  gp.axes=[0,-.8,0,-.8];poll();assert.equal(last().N,122);
  // Center only the camera stick; the held drive command remains valid.
  gp.axes=[0,-.8,0,0];poll();gp.axes=[0,-.8,0,-.8];poll();tick(150);look(0,-1);
  gp.buttons[3].pressed=true;poll();assert.equal(last().N,100);
  gp.buttons[3].pressed=false;poll();
  // A second STOP edge works even during global neutral gate.
  const before=sent.length;gp.buttons[3].pressed=true;poll();assert.equal(sent.length,before+1);assert.equal(last().N,100);
  gp.buttons[3].pressed=false;
});
reviewCheck("delayed steering timer cannot resume a stale pilot",()=>{
  key("d","KeyD");assert.equal(last().N,122);
  const old=sent.length;turnTick(2000);
  assert(!sent.slice(old).map(JSON.parse).some(x=>x.N===122 && (x.D1||x.D2)),
         "stale virtual steering issued a fresh nonzero body command");
  assert(!run('pilotIntent'));assert.equal(run('inputSources.keyboard.driveKeys.size'),0);
  expectNoSend(()=>key("d","KeyD",false,true));key("d","KeyD",true);
  key("d","KeyD");assert.equal(last().N,122);
  // An ordinary key edge may be delivered before the delayed timer.
  now+=2000;key("w","KeyW");assert.equal(last().N,100);
  assert.equal(run("inputSources.keyboard.driveKeys.size"),0);
  key("d","KeyD",true);key("w","KeyW",true);
});

// The camera board reports a UNO firmware that does not match.
{
  run('wantsSession=true;connect()');WS.last.onopen();WS.last.onmessage({data:'{link_up}'});
  const warning=element('unoWarning'),told=v=>WS.last.onmessage({data:JSON.stringify({uno_firmware:v})});
  told('old_firmware');
  assert(!warning.hidden&&/do not match/.test(warning.textContent),'mismatch stays on screen');
  told('no_reply');
  assert(!warning.hidden&&/does not answer/.test(warning.textContent));
  told('matched');
  assert(warning.hidden,'warning ends with a matching UNO');
  told('other_version');
  WS.last.close();
  assert(warning.hidden,'a new session gets its own report');
}
console.log('UNO firmware warning: checks passed');
