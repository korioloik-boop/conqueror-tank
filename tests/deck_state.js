// Test the actual embedded deck script with a small DOM/WebSocket double.
// This is a JS logic test, not a browser or camera hardware emulator.
const fs = require('fs');
const vm = require('vm');
const assert = require('assert');
const code = fs.readFileSync('deck/index.html','utf8').split('<script>')[1].split('</script>')[0];
const elements = new Map(), events = new Map(), intervals = [], sent = [];
function element(id){
  if (!elements.has(id)) elements.set(id,{
    style:{},dataset:{},value:'90',textContent:'',className:'',
    classList:{toggle(){},remove(){},contains(){return false;},add(){}},
    addEventListener(){},setPointerCapture(){},blur(){},appendChild(){},
  });
  return elements.get(id);
}
class WS {
  static OPEN=1;
  constructor(){this.readyState=1; this.bufferedAmount=0; WS.last=this;}
  send(msg){sent.push(msg);}
}
const document={
  hidden:false,hasFocus:()=>true,getElementById:element,querySelectorAll:()=>[],
  querySelector:()=>null,addEventListener:(name,fn)=>events.set(name,fn),
  createElement:()=>element('temp'),body:{appendChild(){}}
};
const c = vm.createContext({
  console,document,WebSocket:WS,location:{search:'?proxy=1',protocol:'http:',host:'localhost'},
  URLSearchParams,URL,TextDecoder,AbortController,Uint8Array,Blob,performance,
  navigator:{getGamepads:()=>[]},localStorage:{getItem:()=>null,setItem(){}},
  fetch:()=>new Promise(()=>{}),requestAnimationFrame:()=>{},
  setTimeout:()=>0,clearTimeout(){},setInterval:(fn,ms)=>{intervals.push({fn,ms});return 1},
  clearInterval(){},addEventListener:(name,fn)=>events.set(name,fn)
});
vm.runInContext(code,c);
WS.last.onopen(); WS.last.onmessage({data:'{link_up}'});
assert.equal(sent.length,0,'opening as spectator does not send STOP');
vm.runInContext('drive(1)',c);
assert.equal(sent.length,0,'no drive with stale video');
vm.runInContext('videoState(true,"VIDEO LIVE"); drive(1)',c);
assert.equal(JSON.parse(sent.at(-1)).N,102);
intervals.find(x=>x.ms===350).fn();
assert.equal(JSON.parse(sent.at(-1)).N,121);
events.get('blur')();
assert.equal(JSON.parse(sent.at(-1)).N,100);
const count=sent.length;
intervals.find(x=>x.ms===350).fn();
assert.equal(sent.length,count,'focus loss clears motion intent, no renewals');
vm.runInContext('videoState(true,"VIDEO LIVE"); drive(1)',c);
WS.last.onclose();
const after=sent.length;
WS.last.onopen();WS.last.onmessage({data:'{link_up}'});
intervals.find(x=>x.ms===350).fn();
assert.equal(sent.length,after,'reconnect does not replay a held move');
vm.runInContext('videoState(true,"VIDEO LIVE"); drive(1); lastDecoded=0; openedAt=performance.now()-5000',c);
intervals.find(x=>x.ms===500).fn();
assert.equal(JSON.parse(sent.at(-1)).N,100,'stale decoded video stops motion');
console.log('Deck state: 6 checks passed');
