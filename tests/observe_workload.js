/* Ordinary passive collector against mocked existing page/socket; no I/O. */
const assert=require("node:assert/strict");
const {observe,percentiles}=require("../tools/observe_workload.js");
(async()=>{
  let now=0,index=0,listener=null,fetches=[];
  const socket={readyState:1,send(){throw Error("collector must never send")},addEventListener(type,fn){assert.equal(type,"message");listener=fn;},removeEventListener(type,fn){assert.equal(fn,listener);listener=null;}};
  const env={socket,currentSocket:()=>socket,diagUrl:"http://mock.invalid/video-diag?sid=mockSID&k=mockSECRET",locationHref:"http://mock.invalid/",
    hidden:()=>false,diagnosticsOpen:()=>true,now:()=>now,raf:fn=>{now+=7;fn();},viewer:()=>({rx:index*10,decoded:index*10,presented:index*9,busy:0,invalid:0,errors:0}),
    sleep:async ms=>{now+=ms;listener({data:'{"dispatch":"accepted","ticket":999,"private":"not-for-report"}'});listener({data:"{d_42}"});listener({data:"{t_ok}"});},
    fetchJson:async url=>{
      assert.equal(url.searchParams.get("k"),"mockSECRET");assert.equal(url.searchParams.get("sid"),"mockSID");
      fetches.push(url.pathname);now+=2;
      if(url.pathname==="/video-diag"){
        index++;return {version:1,sample_us:index*5000000,captured:index*10,sent:index*9,sent_bytes:index*2000,capture_fail:0,send_fail:0,private:"not-for-report",network:{rx:index*4,accepted:index*4,rejected:0,enqueued:index*4,sent:index*4,dropped_full:0,dropped_closed:0,would_block:0,failed:0,status_full:0,post_fail:0}};
      }
      assert.equal(url.pathname,"/dispatch");return {accepted:index*4,written:index*4,busy:0,invalid:0,not_owner:0,no_intent:0,superseded:0,cancelled:0,expired:0,pending:0,high_water:2,writer_waits:0,notices_dropped:0};
    }};
  const r=await observe(env,3,5000);
  assert.equal(r.result,"complete");assert.equal(listener,null);
  assert.deepEqual(fetches,["/video-diag","/dispatch","/video-diag","/dispatch","/video-diag","/dispatch"]);
  assert.equal(r.snapshots.length,3);assert.equal(r.intervals.length,2);
  assert.ok(r.intervals.every(x=>x.valid));assert.equal(r.intervals[0].per_second.capture,2);
  assert.equal(r.observed_messages.dispatch.accepted,2);assert.equal(r.observed_messages.range_replies,2);assert.equal(r.observed_messages.generic_replies,2);
  assert.deepEqual(r.latency_ms.range_reply_listener_to_render_opportunity,{samples:2,p50:7,p95:7,p99:7,max:7});
  assert.equal(r.latency_ms.request_to_reply,null);assert.equal(r.latency_ms.uno_processing,null);
  const text=JSON.stringify(r);for(const privateValue of ["mockSID","mockSECRET","not-for-report","mock.invalid","ticket"])assert.ok(!text.includes(privateValue));
  assert.equal(percentiles([]).p95,null);
  console.log("Read-only prior-session collector: sequential samples, masked credentials, browser-local render age only");
})().catch(err=>{console.error(err);process.exitCode=1;});
