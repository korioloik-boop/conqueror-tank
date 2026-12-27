// Deterministic NORMAL-WORKLOAD model; no device I/O, network, or real motion.
// Exercise the actual bounded state policies using host-only synthetic clocks.
#include "../esp32-cam-sta/command_dispatch.h"
#include "../esp32-cam-sta/network_outbox.h"
#include "../esp32-cam-sta/video_metrics.h"
#include <algorithm>
#include <cassert>
#include <deque>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace cd = command_dispatch;
namespace no = network_outbox;
namespace vd = video_diag;
namespace {
constexpr int Duration = 12000, Start = 100, Inbound = 4, Outbound = 4;
constexpr int Tick = 5, VideoPeriod = 100, RenderPeriod = 17;
constexpr int Baud = 9600, Token = 1, Source = 4;
constexpr size_t Internal = std::numeric_limits<size_t>::max();
struct Clock { uint32_t now=0; uint32_t operator()() const { return now; } };
struct Lock { void lock() {} void unlock() {} }; // single-threaded host model
struct Record {
  std::string kind, command, reply;
  cd::Frame frame;
  int issued=-1, admitted=-1, status_sent=-1, status_received=-1;
  int handoff=-1, uart_start=-1, uno_received=-1, uno_start=-1, uno_done=-1;
  int reply_start=-1, reply_received=-1, reply_sent=-1, browser_reply=-1, ui_range=-1;
  std::string admission="unobserved", exceptional="none";
  uint32_t ticket=0;
  unsigned replaced=0;
};
struct ReplyEvent { int at; size_t index; std::string text; };
struct Delivery { size_t index; std::string text; bool admission=false; };
cd::Frame stop() {
  cd::Frame f;
  constexpr char bytes[]="{\"N\":100}";
  assert(f.assign(cd::Kind::Stop,100,bytes,sizeof(bytes)-1));
  return f;
}
int wire_ms(size_t bytes) { return int((bytes*10000+Baud-1)/Baud); }
Record request(int at,const char* kind,cd::Kind type,unsigned n,std::string bytes,std::string reply) {
  Record r;
  r.kind=kind; r.command=std::move(bytes); r.reply=std::move(reply); r.issued=at;
  assert(r.frame.assign(type,uint8_t(n),r.command.data(),r.command.size()));
  return r;
}
std::vector<Record> inputs(bool continuous) {
  std::vector<Record> records;
  // Sparse changes or sustained changes at the current cockpit's nominal 150ms cadence.
  // Test fixtures are never sent to any device. Payloads retain the existing H/N/D fields.
  for(int t=Start;t<Duration;t+=(continuous?150:1200)){
    const int value=(t/150)%2?90:105;
    records.push_back(request(t,"drive",cd::Kind::DriveLatest,120,
      "{\"H\":\"t\",\"N\":120,\"D1\":"+std::to_string(value)+",\"D2\":1,\"D3\":"+std::to_string(value)+",\"D4\":1}","{t_ok}"));
  }
  for(int t=Start+50;t<Duration;t+=(continuous?150:300)){
    const int value=(t/150)%2?92:88;
    records.push_back(request(t,"pan",cd::Kind::Pan,5,"{\"H\":\"t\",\"N\":5,\"D1\":1,\"D2\":"+std::to_string(value)+"}","{t_ok}"));
    if(continuous)records.push_back(request(t,"tilt",cd::Kind::Tilt,5,"{\"H\":\"t\",\"N\":5,\"D1\":2,\"D2\":"+std::to_string(value)+"}","{t_ok}"));
  }
  for(int t=Start+350;t<Duration;t+=350)
    records.push_back(request(t,"renewal",cd::Kind::Keepalive,121,"{\"H\":\"t\",\"N\":121}",""));
  for(int t=Start+700;t<Duration;t+=700)
    records.push_back(request(t,"range",cd::Kind::Query,21,"{\"H\":\"d\",\"N\":21,\"D1\":2}","{d_42}"));
  records.push_back(request(Duration,"release",cd::Kind::Stop,100,"{\"H\":\"t\",\"N\":100}","{ok}"));
  std::stable_sort(records.begin(),records.end(),[](const Record& a,const Record& b){return a.issued<b.issued;});
  return records;
}
// All fields below are either production state counters or host model trace
// observations. Reply identity comes from a shadow host-only queue; the real
// wire's repeated H tags do not establish this correlation.
void run(bool continuous) {
  auto rows=inputs(continuous);
  cd::State dispatcher(stop());
  Clock clock; Lock lock;
  no::State<Clock,Lock> outbox(clock,lock);
  vd::Metrics video;
  assert(dispatcher.open(Source,Token));outbox.open(Token,no::Channel::web);
  std::map<uint32_t,size_t> by_ticket;
  std::deque<ReplyEvent> rx;
  std::deque<Delivery> status_meta, telemetry_meta;
  int tx_free=0, next_normal=0, uno_free=0, reply_free=0;
  unsigned wire_bytes=0, reply_bytes=0, in_flight_internal=0;
  size_t cursor=0;
  auto publishStatus=[&](size_t index,std::string text,bool admission){
    assert(outbox.publishStatus(Token,text.data(),text.size()));
    status_meta.push_back({index,std::move(text),admission});
  };
  auto write=[&](const cd::Frame& f,bool urgent){
    const int now=int(clock.now);
    if(!urgent && now<next_normal)return false;
    // Normal wire service only. Mirrors byte-time pacing, with ample modeled
    // UART capacity; a priority handoff may sit behind already queued bytes.
    const int start=std::max(now,tx_free),end=start+wire_ms(f.len);
    tx_free=end;next_normal=end+1;wire_bytes+=f.len;
    const size_t index=f.ticket?by_ticket.at(f.ticket):Internal;
    const int uno_start=std::max(end,uno_free);
    const int done=uno_start+(f.kind==cd::Kind::Query?4:2); // explicit MODEL assumption
    uno_free=done;
    std::string reply="{ok}"; // boot-internal STOP
    if(index!=Internal){
      auto& row=rows[index];row.handoff=now;row.uart_start=start;row.uno_received=end;
      row.uno_start=uno_start;row.uno_done=done;reply=row.reply;
    }else ++in_flight_internal;
    if(!reply.empty()){
      const int reply_start=std::max(done,reply_free);
      reply_free=reply_start+wire_ms(reply.size());reply_bytes+=unsigned(reply.size());
      rx.push_back({reply_free,index,reply});
      if(index!=Internal){rows[index].reply_start=reply_start;rows[index].reply_received=reply_free;}
    }
    return true;
  };
  for(int t=0;t<=Duration+1000;++t){
    clock.now=uint32_t(t);
    // Normal synthetic video progress, independent path. We do not invent
    // shared CPU, wireless or contention costs from this frame cadence.
    if(t<Duration&&t%VideoPeriod==0){
      const auto seq=uint32_t(t/VideoPeriod+1);const int64_t stamp=int64_t(t)*1000;
      video.acquire(seq,8192,stamp,stamp,stamp+1000);
      video.finish(true,seq,8192,stamp,stamp+1000,stamp+3000);
    }
    while(cursor<rows.size()&&rows[cursor].issued+Inbound==t){
      auto& row=rows[cursor];row.admitted=t;
      // Actual adapter normalizes user release to canonical STOP.
      const auto res=dispatcher.submit(row.frame.kind==cd::Kind::Stop?stop():row.frame,Source,uint32_t(t));
      row.admission=cd::name(res.status);row.ticket=res.ticket;row.replaced=res.replaced;
      if(res.ticket)by_ticket.emplace(res.ticket,cursor);
      outbox.received(Token);outbox.command(Token,res.accepted());
      std::string text="{\"dispatch\":\""+row.admission+"\",\"N\":"+std::to_string(res.opcode)+",\"ticket\":"+std::to_string(res.ticket)+",\"replaced\":"+std::to_string(res.replaced)+"}";
      publishStatus(cursor,std::move(text),true);
      ++cursor;
    }
    if(t<Duration && t>0 && t%1000==0)outbox.received(Token); // connectivity-only heartbeat
    if(t%Tick==0)dispatcher.tick(uint32_t(t),write);
    if(t%50==0){
      cd::Notice notice;
      if(dispatcher.notice(notice)){
        const auto index=by_ticket.at(notice.ticket);
        rows[index].exceptional=cd::name(notice.outcome);
        std::string text="{\"dispatch\":\""+rows[index].exceptional+"\",\"N\":"+std::to_string(notice.opcode)+",\"ticket\":"+std::to_string(notice.ticket)+"}";
        publishStatus(index,std::move(text),false);
      }
    }
    while(!rx.empty()&&rx.front().at==t){
      const auto event=std::move(rx.front());rx.pop_front();
      if(telemetry_meta.size()==no::TelemetrySlots)telemetry_meta.pop_front();
      outbox.publishFor(Token,event.text.data(),event.text.size());
      telemetry_meta.push_back({event.index,event.text,false});
    }
    if(t%Tick==0){
      if(const auto job=outbox.reserveWebJob()){
        no::Message msg;
        assert(outbox.takeWeb(job,msg));
        auto& pending=msg.status?status_meta:telemetry_meta;
        assert(!pending.empty());
        auto meta=std::move(pending.front());pending.pop_front();
        assert(meta.text==std::string(msg.bytes,msg.length));
        uint8_t wire[no::MaxPayload+4];assert(no::webFrame(msg,wire)>0);
        if(meta.index!=Internal){
          auto& row=rows[meta.index];
          if(msg.status&&meta.admission){row.status_sent=t;row.status_received=t+Outbound;}
          if(!msg.status){
            row.reply_sent=t;row.browser_reply=t+Outbound;
            // Production deck renders range replies but not generic {t_ok}.
            if(row.kind=="range")row.ui_range=((row.browser_reply+RenderPeriod-1)/RenderPeriod)*RenderPeriod;
          }
        }
        outbox.completed(no::Outcome::sent);outbox.finishWebJob(job);
      }
    }
    const auto d=dispatcher.metrics();const auto n=outbox.snapshot();
    assert(d.accepted==d.written+d.superseded+d.cancelled+d.expired+d.pending);
    assert(d.pending<=cd::Capacity+2 && d.high_water<=cd::Capacity+2);
    assert(n.depth<=no::TelemetrySlots+no::StatusSlots);
    assert(n.depth==status_meta.size()+telemetry_meta.size());
  }
  const auto d=dispatcher.metrics();const auto n=outbox.snapshot();
  assert(cursor==rows.size()&&rx.empty()&&status_meta.empty()&&telemetry_meta.empty());
  assert(d.pending==0&&n.depth==0&&n.status_full==0);
  std::cout<<"{\"profile\":\""<<(continuous?"sustained_inputs":"occasional_inputs")<<"\",\"active_ms\":"<<Duration
           <<",\"wire_bytes\":"<<wire_bytes<<",\"reply_bytes\":"<<reply_bytes<<",\"internal_write_count\":"<<in_flight_internal
           <<",\"dispatcher\":{\"accepted\":"<<d.accepted<<",\"busy\":"<<d.busy<<",\"invalid\":"<<d.invalid<<",\"not_owner\":"<<d.not_owner
           <<",\"no_intent\":"<<d.no_intent<<",\"written\":"<<d.written<<",\"superseded\":"<<d.superseded<<",\"cancelled\":"<<d.cancelled
           <<",\"expired\":"<<d.expired<<",\"pending\":"<<unsigned(d.pending)<<",\"high_water\":"<<unsigned(d.high_water)
           <<",\"writer_waits\":"<<d.writer_waits<<",\"notices_dropped\":"<<d.notices_dropped<<"}"
           <<",\"network\":{\"rx\":"<<n.rx<<",\"accepted\":"<<n.accepted<<",\"rejected\":"<<n.rejected<<",\"enqueued\":"<<n.enqueued
           <<",\"sent\":"<<n.sent<<",\"dropped_full\":"<<n.dropped_full<<",\"dropped_closed\":"<<n.dropped_closed
           <<",\"would_block\":"<<n.would_block<<",\"failed\":"<<n.failed<<",\"status_full\":"<<n.status_full<<",\"post_fail\":"<<n.post_fail
           <<",\"depth\":"<<n.depth<<",\"high_water\":"<<n.high_water<<"}"
           <<",\"video\":{\"captured\":"<<video.captured<<",\"sent\":"<<video.sent<<",\"sent_bytes\":"<<video.sent_bytes<<"},\"records\":[";
  bool first=true;
  for(const auto& r:rows){
    if(!first)std::cout<<',';
    first=false;
    std::cout<<"{\"kind\":\""<<r.kind<<"\",\"bytes\":"<<r.command.size()<<",\"reply_bytes\":"<<r.reply.size()
             <<",\"admission\":\""<<r.admission<<"\",\"exceptional\":\""<<r.exceptional<<"\",\"ticket\":"<<r.ticket<<",\"replaced\":"<<r.replaced
             <<",\"issued\":"<<r.issued<<",\"admitted\":"<<r.admitted<<",\"status_sent\":"<<r.status_sent<<",\"status_received\":"<<r.status_received
             <<",\"handoff\":"<<r.handoff<<",\"uart_start\":"<<r.uart_start<<",\"uno_received\":"<<r.uno_received<<",\"uno_start\":"<<r.uno_start<<",\"uno_done\":"<<r.uno_done
             <<",\"reply_start\":"<<r.reply_start<<",\"reply_received\":"<<r.reply_received<<",\"reply_sent\":"<<r.reply_sent
             <<",\"browser_reply\":"<<r.browser_reply<<",\"ui_range\":"<<r.ui_range<<"}";
  }
  std::cout<<"]}";
}
} // namespace
int main(){std::cout<<'[';run(false);std::cout<<',';run(true);std::cout<<"]\n";}
