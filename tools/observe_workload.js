/* Optional read-only sampling from an EXISTING admitted cockpit tab.
 * Paste this file in that tab's DevTools console with Diagnostics open.
 * Samples the existing /video-diag and /dispatch endpoints sequentially,
 * and observes received messages. It never sends WebSocket commands,
 * opens another session, changes settings, or prints a URL/token/SID.
 */
(() => {
  "use strict";
  const dispatchFields = ["accepted","busy","invalid","not_owner","no_intent","written","superseded","cancelled","expired","pending","high_water","stop_requests","stop_written","writer_waits","notices_dropped"];
  const videoFields = ["sample_us","captured","sent","jpeg_bytes","sent_bytes","capture_fail","duplicate","lock_miss","send_fail","http_stack_min_bytes","stream_stack_min_bytes","reset_reason","sta_reconnects"];
  const networkFields = ["rx_age_ms","accept_age_ms","reject_age_ms","rx","accepted","rejected","depth","high_water","enqueued","sent","dropped_full","dropped_closed","would_block","failed","status_full","post_fail","worker_stack_min_bytes"];
  const memoryFields = ["free_bytes","min_free_bytes","largest_free_bytes"];
  const viewerFields = ["rx","decoded","presented","busy","invalid","errors"];
  const statuses = ["accepted","busy","invalid","not_owner","no_intent","cancelled","expired","written","superseded"];
  const numeric = (obj, fields) => Object.fromEntries(fields.map(k => [k, Number.isFinite(obj?.[k]) ? obj[k] : null]));
  const percentiles = values => {
    const v = [...values].sort((a,b) => a-b);
    const rank = p => v.length ? v[Math.ceil(v.length*p/100)-1] : null;
    return {samples:v.length,p50:rank(50),p95:rank(95),p99:rank(99),max:v.length?v[v.length-1]:null};
  };
  const delta = (a,b,fields) => Object.fromEntries(fields.map(k => [k,
    Number.isFinite(a[k])&&Number.isFinite(b[k])&&b[k]>=a[k]?b[k]-a[k]:null]));
  const dispatchCounterFields = ["accepted","busy","invalid","not_owner","no_intent","written","superseded","cancelled","expired","writer_waits","notices_dropped"];
  const videoCounterFields = ["captured","sent","sent_bytes","capture_fail","send_fail"];
  const netCounterFields = ["rx","accepted","rejected","enqueued","sent","dropped_full","dropped_closed","would_block","failed","status_full","post_fail"];
  function compare(a,b) {
    const us=b.video.sample_us-a.video.sample_us;
    const dispatch=delta(a.dispatch,b.dispatch,dispatchCounterFields), video=delta(a.video,b.video,videoCounterFields);
    const network=delta(a.network,b.network,netCounterFields), viewer=delta(a.viewer,b.viewer,viewerFields);
    // Do not infer valid rates across restart/reload, reset or missing counters.
    if(!Number.isFinite(a.video.sample_us)||!Number.isFinite(b.video.sample_us)||us<=0||
       [...Object.values(dispatch),...Object.values(video),...Object.values(network),...Object.values(viewer)].some(x=>x===null))
      return {valid:false,reason:"counter_discontinuity_or_missing"};
    const ds=(b.dispatch_polled_ms-a.dispatch_polled_ms)/1000;
    const bs=(b.browser_ms-a.browser_ms)/1000;
    if(ds<=0||bs<=0)return {valid:false,reason:"clock_discontinuity"};
    const s=us/1e6;
    return {valid:true,video_window_s:s,approx_dispatch_window_s:ds,browser_window_s:bs,
      delta:{dispatch,video,network,viewer},
      per_second:{capture:video.captured/s,sent:video.sent/s,jpeg_bytes:video.sent_bytes/s,
        written:dispatch.written/ds,admitted:dispatch.accepted/ds,viewer_rx:viewer.rx/bs,viewer_render_opportunities:viewer.presented/bs}};
  }
  async function observe(env, count=4, spacingMs=5000) {
    if(!Number.isInteger(count)||count<2||count>12||!Number.isFinite(spacingMs)||spacingMs<5000)throw Error("Invalid sampling interval");
    const socket=env.socket, ok=()=>!env.hidden()&&env.diagnosticsOpen()&&env.currentSocket()===socket&&socket?.readyState===1;
    if(!ok())throw Error("An existing visible admitted cockpit with Diagnostics open is required");
    const videoUrl=new URL(env.diagUrl,env.locationHref);
    if(videoUrl.pathname!=="/video-diag")throw Error("Unsupported diagnostic endpoint");
    const dispatchUrl=new URL(videoUrl);dispatchUrl.pathname="/dispatch";
    const start=env.now(), snapshots=[], rangeRender=[];
    const messages={dispatch:Object.fromEntries(statuses.map(x=>[x,0])),range_replies:0,generic_replies:0,render_samples_omitted:0};
    let listening=true,reason="complete";
    const onMessage=e=>{
      if(!listening||!ok()||typeof e.data!=="string")return;
      if(e.data.startsWith('{"dispatch":')){
        try{const x=JSON.parse(e.data);if(statuses.includes(x.dispatch))messages.dispatch[x.dispatch]++;}catch(_){}
      }else if(/^\{d_\d+\}$/.test(e.data)){
        messages.range_replies++;
        const at=env.now();
        // Observe an opportunity after this message, not scanout or a physical reading age.
        env.raf(()=>{
          if(!listening)return;
          if(!ok()||rangeRender.length>=256){messages.render_samples_omitted++;return;}
          const elapsed=env.now()-at;if(Number.isFinite(elapsed)&&elapsed>=0)rangeRender.push(elapsed);
        });
      }else if(e.data==="{ok}"||/^\{[a-zA-Z0-9]+_ok\}$/.test(e.data))messages.generic_replies++;
    };
    socket.addEventListener("message",onMessage);
    try{
      for(let i=0;i<count;i++){
        if(i)await env.sleep(spacingMs);
        if(!ok()){reason="session_or_visibility_changed";break;}
        const before=env.now();
        const v=await env.fetchJson(videoUrl);
        const videoPolled=env.now();
        if(!ok()){reason="session_or_visibility_changed";break;}
        const d=await env.fetchJson(dispatchUrl);
        const after=env.now();
        if(!ok()){reason="session_or_visibility_changed";break;}
        if(v?.version!==1||!Number.isFinite(v.sample_us)||!Number.isFinite(d?.accepted)){
          reason="unsupported_diagnostics";break;
        }
        snapshots.push({browser_ms:after-start,video_polled_ms:videoPolled-start,dispatch_polled_ms:after-start,
          poll_duration_ms:after-before, simulated:v.simulated===true,
          video:numeric(v,videoFields), network:numeric(v.network,networkFields),
          internal:numeric(v.internal,memoryFields),psram:numeric(v.psram,memoryFields),
          viewer:numeric(env.viewer(),viewerFields),dispatch:numeric(d,dispatchFields)});
      }
    }catch(_){reason="diagnostic_request_failed";} // Never expose errors containing private URL/query strings.
    finally{listening=false;socket.removeEventListener("message",onMessage);}
    return {
      schema_version:1,classification:"passive_browser_counter_observation",
      result:reason,metadata:{board:null,firmware_commit:null,build_profile:null,uart_baud:null,transport:null,scene:null,conditions:null},
      snapshots,intervals:snapshots.slice(1).map((b,i)=>compare(snapshots[i],b)),
      observed_messages:messages,
      latency_ms:{range_reply_listener_to_render_opportunity:percentiles(rangeRender),
        request_to_admission:null,dispatcher_queue:null,uart_transfer:null,uno_processing:null,request_to_reply:null},
      limitations:"No request ID correlation or shared clock. Status and reply counts do not measure physical motion. Snapshot polls are sequential; range render uses browser-local opportunities only. Fill metadata without private URLs, credentials or identifying network details."
    };
  }
  if(typeof module!=="undefined"&&module.exports){module.exports={observe,percentiles,compare};return;}
  // In the live deck, these are the existing page's lexical variables. This
  // collector creates neither a new connection nor any input event.
  const env={socket:typeof ws==="undefined"?null:ws,currentSocket:()=>ws,
    diagUrl:typeof diagUrl==="undefined"?"":diagUrl,locationHref:location.href,
    diagnosticsOpen:()=>typeof diagEnabled!=="undefined"&&diagEnabled,hidden:()=>document.hidden,
    viewer:()=>vd,now:()=>performance.now(),raf:f=>requestAnimationFrame(f),
    sleep:ms=>new Promise(resolve=>setTimeout(resolve,ms)),
    fetchJson:async url=>{
      const abort=new AbortController(),timeout=setTimeout(()=>abort.abort(),2500);
      try{const r=await fetch(url,{cache:"no-store",redirect:"error",signal:abort.signal});if(!r.ok)throw Error("HTTP diagnostics unavailable");return await r.json();}
      finally{clearTimeout(timeout);}
    }};
  observe(env).then(result=>console.log(JSON.stringify(result,null,2))).catch(()=>console.log("Observation requires the existing visible cockpit and open Diagnostics panel."));
})();
