#pragma once
// Static UI only. No configuration, tokens, or saved passwords templated here.
static const char WIFI_SETUP_PAGE[] = R"HTML(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Conqueror Wi-Fi setup</title>
<style>body{max-width:38rem;margin:auto;padding:1rem;font:1rem system-ui;background:#182028;color:#fff}
fieldset{border:1px solid #688;margin:1rem 0}input,button{box-sizing:border-box;font:inherit;padding:.45rem;margin:.25rem 0}input{width:100%}button{cursor:pointer}output{color:#acf}</style>
<h1>Wi-Fi setup</h1><p>Park the robot first. Keep your phone connected to its hotspot, even without Internet.</p>
<p>Station: <strong id="state">…</strong>. <span id="busy"></span></p>
<fieldset><legend>Router (2.4 GHz)</legend>
<button id="scan" type="button">Find nearby networks</button> <span id="scaninfo"></span>
<form id="station"><label>Network name (or enter a hidden SSID)<input id="ssid" list="networks" maxlength="32" required></label><datalist id="networks"></datalist>
<label>Router password (leave blank for an open network)<input id="staKey" type="password" maxlength="63" autocomplete="new-password"></label>
<button>Save router</button></form><button id="aponly">Use hotspot only</button></fieldset>
<fieldset><legend>Robot hotspot</legend><p>Saving disconnects this phone. Rejoin using the new name and password.</p>
<form id="hotspot"><label>New hotspot name<input id="ap" maxlength="32" required></label>
<label>New password (8–63 bytes)<input id="apKey" type="password" minlength="8" maxlength="63" required autocomplete="new-password"></label>
<button>Save hotspot</button></form></fieldset>
<button id="reset">Restore flashed Wi-Fi defaults</button>
<p><output id="message" aria-live="polite"></output></p>
<script>
'use strict';
const by=id=>document.getElementById(id);
let polling=false;
async function poll(){
 if(polling)return; polling=true;
 try{
  let r=await fetch('status',{cache:'no-store'}); if(!r.ok)throw Error();
  let s=await r.json();by('state').textContent=s.state;
  by('busy').textContent=s.storage_error?'Settings storage unavailable.':s.pending?'Applying settings…':'';
  by('scaninfo').textContent=s.scanning?'Scanning…':s.scan_failed?'Scan failed; enter the SSID.':'';
  by('networks').replaceChildren(...s.nearby.map(n=>{let o=document.createElement('option');o.value=n;return o;}));
 }catch{by('state').textContent='offline: reconnect to the robot hotspot';}finally{polling=false;}
}
async function action(op,name='',key=''){
 try{
  let r=await fetch('action',{method:'POST',headers:{'X-Wifi-Setup':'1','Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({op,name,key}),cache:'no-store'});
  by('message').textContent=await r.text();
 }catch{by('message').textContent='Connection changed. Rejoin the hotspot and check status.';}
 poll();
}
by('station').onsubmit=e=>{e.preventDefault();action('station',by('ssid').value,by('staKey').value);by('staKey').value='';};
by('hotspot').onsubmit=e=>{e.preventDefault();if(confirm('Change hotspot and disconnect this phone?')){action('hotspot',by('ap').value,by('apKey').value);by('apKey').value='';}};
by('aponly').onclick=()=>action('ap-only');by('scan').onclick=()=>action('scan');
by('reset').onclick=()=>{if(confirm('Restore Wi-Fi settings from the flashed firmware?'))action('reset');};
poll();setInterval(poll,2500);
</script></html>)HTML";
