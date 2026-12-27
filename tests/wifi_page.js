// Exercise the embedded page's actual handlers with a fake DOM and fetch.
// No radio/physical actions. No fixed credentials in this fixture.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const {randomBytes} = require('node:crypto');
const source = fs.readFileSync(path.join(__dirname, '../esp32-cam-sta/wifi_setup_page.h'), 'utf8');
const code = source.match(/<script>([\s\S]+?)<\/script>/)[1];
const elements = new Map(), posts = [];
const element = id => {
  if (!elements.has(id)) elements.set(id, {value:'', replaceChildren(...opts){ this.options=opts; }});
  return elements.get(id);
};
let accept=true, offline=false;
const context = {
  document:{getElementById:element,createElement:()=>({})}, URLSearchParams,
  confirm:()=>accept, setInterval(){},
  async fetch(url, opt={}) {
    if (offline) throw Error();
    assert.equal(opt.cache, 'no-store');
    if (url==='status') return {ok:true, json:async()=>({state:'connected',nearby:['visible <network>']})};
    assert.equal(url,'action'); assert.equal(opt.method,'POST');
    assert.equal(opt.headers['X-Wifi-Setup'],'1');
    assert.equal(opt.headers['Content-Type'],'application/x-www-form-urlencoded');
    posts.push(Object.fromEntries(opt.body)); return {text:async()=>'Saved.'};
  }
};
const settle=()=>new Promise(r=>setImmediate(r));
async function run(){
  vm.runInNewContext(code,context);await settle();
  assert.equal(element('state').textContent,'connected');
  assert.equal(element('networks').options[0].value,'visible <network>');
  const password=randomBytes(16).toString('hex');
  element('ssid').value='hidden & office';element('staKey').value=password;
  element('station').onsubmit({preventDefault(){}});await settle();
  assert.deepEqual(posts.pop(),{op:'station',name:'hidden & office',key:password});
  assert.equal(element('staKey').value,'');
  accept=false; element('reset').onclick();assert.equal(posts.length,0);
  accept=true;element('ap').value='new hotspot';element('apKey').value=password;
  element('hotspot').onsubmit({preventDefault(){}});await settle();
  assert.equal(posts.pop().op,'hotspot');assert.equal(element('apKey').value,'');
  element('scan').onclick();await settle();assert.equal(posts.pop().op,'scan');
  element('aponly').onclick();await settle();assert.equal(posts.pop().op,'ap-only');
  element('reset').onclick();await settle();assert.equal(posts.pop().op,'reset');
  offline=true;await vm.runInNewContext('poll()',context);assert.match(element('state').textContent,/offline/);
}
run().catch(e=>{console.error(e.message);process.exitCode=1;});
