#include "../esp32-cam-sta/command_dispatch.h"
#include <cassert>
#include <vector>
#include <stdint.h>

using namespace command_dispatch;
static Frame frame(Kind k,uint8_t n,const char* data) {
  Frame f;
  assert(f.assign(k,n,data,strlen(data)));
  return f;
}
static Frame stop() { return frame(Kind::Stop,100,"{\"N\":100}"); }
static Frame driveNeutral() {return frame(Kind::DriveNeutral,122,"{\"N\":122,\"D1\":0,\"D2\":0}");}
static Frame cameraNeutral() {return frame(Kind::CameraNeutral,123,"{\"N\":123,\"D1\":0,\"D2\":0}");}
static Frame lookA() {return frame(Kind::CameraLatest,123,"{\"N\":123,\"D1\":-1,\"D2\":1}");}
static Frame lookB() {return frame(Kind::CameraLatest,123,"{\"N\":123,\"D1\":1,\"D2\":0}");}
static Frame bodyDrive() {return frame(Kind::DriveLatest,122,"{\"N\":122,\"D1\":500,\"D2\":0}");}
static Frame moveA() { return frame(Kind::DriveLatest,120,"{\"N\":120,\"D1\":100,\"D2\":1,\"D3\":100,\"D4\":1}"); }
static Frame moveB() { return frame(Kind::DriveLatest,120,"{\"N\":120,\"D1\":90,\"D2\":1,\"D3\":90,\"D4\":1}"); }
static Frame keep() { return frame(Kind::Keepalive,121,"{\"N\":121}"); }
static Frame pan() { return frame(Kind::Pan,5,"{\"N\":5,\"D1\":1,\"D2\":91}"); }
static Frame tilt() { return frame(Kind::Tilt,5,"{\"N\":5,\"D1\":2,\"D2\":85}"); }
static Frame both() { return frame(Kind::Both,5,"{\"N\":5,\"D1\":3,\"D2\":90}"); }
static Frame relative() { return frame(Kind::CameraRelative,106,"{\"N\":106,\"D1\":3}"); }
static Frame query() { return frame(Kind::Query,21,"{\"H\":\"d\",\"N\":21,\"D1\":2}"); }
static Frame light() { return frame(Kind::Light,8,"{\"N\":8,\"D1\":0,\"D2\":20,\"D3\":40,\"D4\":60}"); }
static void balanced(const State& s) {
  const auto m=s.metrics();
  assert(m.accepted == m.written+m.superseded+m.cancelled+m.expired+m.pending);
  assert(m.pending<=Capacity+4 && m.high_water<=Capacity+4);
}
struct Writer {
  std::vector<Frame> sent;
  std::vector<bool> priority;
  uint32_t now=0, at=0, duration=0;
  bool pace=false;
  bool operator()(const Frame& f,bool urgent) {
    // Model ordinary 9600 8N1 wire service, not a physical UART measurement.
    if(pace && uint32_t(now-at)<duration)return false;
    sent.push_back(f);priority.push_back(urgent);
    at=now;duration=(uint32_t(f.len)*10000+9599)/9600;
    return true;
  }
};
static void pump(State& s,Writer& w,uint32_t now) { w.now=now;s.tick(now,w);balanced(s); }
static void submit(State& s,Frame f,uint32_t now,int source=4) {
  assert(s.submit(f,source,now).status==Status::Accepted);balanced(s);
}
static void boot(State& s,Writer& w,uint32_t now=0) {
  assert(s.open(4,123));
  pump(s,w,now);
  assert(w.sent.size()==1&&w.sent[0].kind==Kind::Stop&&w.priority[0]);
}
static void normal_targets() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  const auto a=s.submit(moveA(),4,1);
  const auto b=s.submit(moveB(),4,10);
  assert(a.accepted()&&b.accepted()&&a.ticket!=b.ticket&&b.replaced==1);
  // Keepalive is accepted but cannot overtake the first actual move.
  submit(s,keep(),12);
  submit(s,pan(),13);submit(s,tilt(),14);
  assert(s.submit(pan(),4,15).replaced==1);
  // Both axes supersede previous absolute commands, but not a relative step.
  assert(s.submit(both(),4,16).replaced==2);
  submit(s,relative(),17);submit(s,pan(),18);submit(s,tilt(),19);
  submit(s,query(),20);assert(s.submit(query(),4,21).replaced==1);
  balanced(s);
  for(unsigned i=22;i<35;++i)pump(s,w,i);
  assert(w.sent.size()==7);
  assert(w.sent[1].ticket==b.ticket);
  // A move itself arms the lease; the earlier keepalive is superseded.
  assert(w.sent[2].kind==Kind::Both&&w.sent[3].kind==Kind::CameraRelative);
  assert(w.sent[4].kind==Kind::Pan&&w.sent[5].kind==Kind::Tilt&&w.sent[6].kind==Kind::Query);
  assert(s.metrics().pending==0);
  submit(s,keep(),36);pump(s,w,37);
  assert(w.sent.back().kind==Kind::Keepalive);
  // Normal changed target is handed off before a concurrent keepalive.
  submit(s,keep(),40);submit(s,moveA(),41);pump(s,w,42);
  assert(w.sent.back().kind==Kind::DriveLatest&&s.metrics().pending==0);
}
static void normal_neutral_and_session_close() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  submit(s,moveA(),1);pump(s,w,2);
  // Normal mixed discrete requests can fill the bounded ordinary inbox,
  // but neutral and STOP must still be admitted ahead of them.
  for(unsigned i=0;i<Capacity;++i)submit(s,light(),10+i);
  assert(s.submit(query(),4,50).status==Status::Busy);
  submit(s,keep(),55);
  const auto neutral=s.submit(stop(),4,60);
  assert(neutral.accepted()&&s.metrics().pending==1&&!s.metrics().intent);
  pump(s,w,61);
  assert(w.sent.back().ticket==neutral.ticket&&w.priority.back());
  assert(s.submit(keep(),4,62).status==Status::NoIntent);
  // Fresh explicit input may follow a STOP, not old queue contents.
  submit(s,moveB(),64);submit(s,pan(),65);
  pump(s,w,66);
  assert(!s.open(5,124));
  s.close(4);
  assert(s.submit(moveA(),4,67).status==Status::NotOwner);
  assert(s.open(4,125)); // normal reconnect reuses socket descriptor
  submit(s,moveA(),68);
  pump(s,w,69);
  assert(w.sent.back().kind==Kind::Stop&&w.priority.back());
  pump(s,w,70);
  assert(w.sent.back().generation==125&&w.sent.back().kind==Kind::DriveLatest);
  for(size_t i=3;i<w.sent.size();++i)assert(w.sent[i].kind!=Kind::Light);
  Notice notice;
  unsigned oldNotices=0;
  while(s.notice(notice)){assert(notice.generation==123);++oldNotices;}
  assert(oldNotices==Capacity+2);
  balanced(s);
}
static void ordinary_timing() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;
  const uint32_t start=UINT32_MAX-400;
  boot(s,w,start);
  submit(s,moveA(),start+1);pump(s,w,start+2);
  submit(s,query(),start+150);pump(s,w,start+150);
  submit(s,light(),start+350);pump(s,w,start+350);
  // Peripheral traffic does not renew motion. Clock wraps naturally.
  pump(s,w,start+1600);assert(w.sent.back().kind==Kind::Light);
  pump(s,w,start+1601);assert(w.sent.back().kind==Kind::Stop);
  assert(s.submit(keep(),4,start+1602).status==Status::NoIntent);
  // A queued ordinary update that missed its useful time never replays.
  submit(s,moveB(),start+1603);
  pump(s,w,start+1603+PendingMs);
  assert(w.sent.back().kind==Kind::Stop&&s.metrics().expired==1);
  Notice notice;assert(s.notice(notice)&&notice.outcome==Outcome::Expired&&notice.generation==123);
  balanced(s);
}
static void mixed_workload() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;w.pace=true;boot(s,w);
  // A normal mixed workload (two camera axes, changing manual target,
  // periodic range reads and keepalive) at intervals chosen faster than
  // the byte budget. Queue remains bounded and every admission accounted.
  for(uint32_t t=5;t<=5000;t+=5) {
    if(t%100==0) {
      auto r=s.submit(t%200==0?moveA():moveB(),4,t);
      assert(r.accepted()||r.status==Status::Busy);
      r=s.submit(pan(),4,t);assert(r.accepted()||r.status==Status::Busy);
      r=s.submit(tilt(),4,t);assert(r.accepted()||r.status==Status::Busy);
    }
    if(t%350==0) {
      auto r=s.submit(keep(),4,t);assert(r.accepted()||r.status==Status::NoIntent);
    }
    if(t%700==0) {
      auto r=s.submit(query(),4,t);assert(r.accepted()||r.status==Status::Busy);
    }
    pump(s,w,t);
  }
  assert(s.metrics().superseded>0 && s.metrics().writer_waits>0);
  submit(s,stop(),5001);
  for(uint32_t t=5005;t<=5300;t+=5)pump(s,w,t);
  assert(w.sent.back().kind==Kind::Stop&&s.metrics().pending==0);
  balanced(s);
}
static void heading_hint_is_a_target_not_a_mode() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  const auto assisted=frame(Kind::DriveLatest,120,"{\"N\":120,\"D1\":100,\"D2\":1,\"D3\":100,\"D4\":1,\"G\":1}");
  submit(s,assisted,1);pump(s,w,2);
  assert(!strcmp(w.sent.back().bytes,assisted.bytes));
  submit(s,assisted,3);
  assert(s.submit(moveA(),4,4).replaced==1); // unassisted identical tracks supersede flag
  pump(s,w,5);assert(!strcmp(w.sent.back().bytes,moveA().bytes));
  submit(s,assisted,6);
  submit(s,stop(),7); // STOP cancels pending assisted target like any other
  pump(s,w,8);
  assert(w.sent.back().kind==Kind::Stop && w.priority.back() && !s.metrics().pending);
  balanced(s);
}
static void body_intent_is_latest_target() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  const auto body=frame(Kind::DriveLatest,122,"{\"N\":122,\"D1\":500,\"D2\":0,\"G\":1}");
  const auto turn=frame(Kind::DriveLatest,122,"{\"N\":122,\"D1\":500,\"D2\":50}");
  submit(s,moveA(),1);
  assert(s.submit(body,4,2).replaced==1); // old paired target is superseded
  assert(s.submit(turn,4,3).replaced==1); // changed demand/assist still latest
  submit(s,keep(),4);
  pump(s,w,5);assert(!strcmp(w.sent.back().bytes,turn.bytes));
  assert(s.metrics().pending==0);
  // The wire adapter preserves a canonical N122 neutral in the drive-only
  // priority lane. It cancels earlier pending motor input, not camera input.
  submit(s,body,6);
  submit(s,driveNeutral(),7);
  pump(s,w,8);
  assert(w.sent.back().opcode==122&&w.sent.back().kind==Kind::DriveNeutral&&w.priority.back());
  assert(!s.metrics().intent&&!s.metrics().pending);
  balanced(s);
}
static void camera_and_drive_domains() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  submit(s,bodyDrive(),1);submit(s,lookA(),2);
  assert(s.submit(lookB(),4,3).replaced==1);
  pump(s,w,4);pump(s,w,5);
  assert(w.sent.back().kind==Kind::CameraLatest && s.metrics().camera_written && s.metrics().motion_written);
  submit(s,lookA(),6);submit(s,driveNeutral(),7);pump(s,w,8);
  assert(w.sent.back().kind==Kind::DriveNeutral && w.priority.back() && s.metrics().camera_intent);
  pump(s,w,9);assert(w.sent.back().kind==Kind::CameraLatest);
  submit(s,bodyDrive(),10);pump(s,w,11);submit(s,cameraNeutral(),12);pump(s,w,13);
  assert(w.sent.back().kind==Kind::CameraNeutral && w.priority.back() && s.metrics().intent);
  submit(s,keep(),14);pump(s,w,15);assert(w.sent.back().kind==Kind::Keepalive);
  // A direction keeps an earlier explicit position (it may own the other axis),
  // whereas explicit position replaces pending direction and older positions.
  submit(s,pan(),16);assert(s.submit(lookB(),4,17).replaced==0);
  assert(s.submit(both(),4,18).replaced==2);pump(s,w,19);
  assert(w.sent.back().kind==Kind::Both && !s.metrics().camera_intent);
  submit(s,lookA(),20);pump(s,w,21);
  submit(s,driveNeutral(),22);submit(s,cameraNeutral(),23);submit(s,stop(),24);pump(s,w,25);
  assert(w.sent.back().kind==Kind::Stop && s.metrics().pending==0 && !s.metrics().camera_written && !s.metrics().motion_written);
  // Reserved neutral lanes remain admissible with the ordinary inbox full.
  for(uint8_t i=0;i<Capacity;++i)submit(s,light(),26+i);
  submit(s,driveNeutral(),40);submit(s,cameraNeutral(),41);pump(s,w,42);
  assert(w.sent.back().kind==Kind::DriveNeutral && w.priority.back());
  pump(s,w,43);assert(w.sent.back().kind==Kind::CameraNeutral && w.priority.back());
  assert(s.metrics().pending==Capacity);
  submit(s,stop(),44);pump(s,w,45);
  // Camera-only owner disconnect still revokes the whole session.
  submit(s,lookA(),46);pump(s,w,47);s.close(4);pump(s,w,48);
  assert(w.sent.back().kind==Kind::Stop && !s.metrics().camera_intent);
}
static void camera_lease_independence() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  submit(s,bodyDrive(),1);pump(s,w,2);submit(s,lookA(),100);pump(s,w,101);
  pump(s,w,100+camera_intent_wire::LeaseMs);
  assert(w.sent.back().kind==Kind::CameraNeutral && s.metrics().intent && !s.metrics().camera_intent);
  submit(s,lookB(),650);pump(s,w,651);
  pump(s,w,1+ManualLeaseMs);assert(w.sent.back().kind==Kind::DriveNeutral && s.metrics().camera_intent);
  submit(s,lookA(),750);pump(s,w,751);assert(w.sent.back().kind==Kind::DriveNeutral); // repeated release
  pump(s,w,752);assert(w.sent.back().kind==Kind::CameraLatest);
  // Normal release leaves no queued directional command after its barrier.
  submit(s,lookB(),760);submit(s,cameraNeutral(),761);pump(s,w,762);
  assert(w.sent.back().kind==Kind::CameraNeutral && !s.metrics().pending);
}
static void camera_absolute_survives_old_direction_lease() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  submit(s,lookA(),1);pump(s,w,2);
  // A fresh explicit absolute target, pending at the previous direction's
  // lease boundary, must survive expiry of that direction.
  submit(s,both(),480);pump(s,w,501);
  assert(w.sent.back().kind==Kind::CameraNeutral);
  pump(s,w,502);
  assert(w.sent.back().kind==Kind::Both);
  submit(s,pan(),503);submit(s,cameraNeutral(),504);
  pump(s,w,505);assert(w.sent.back().kind==Kind::CameraNeutral);
  pump(s,w,506);assert(w.sent.back().kind==Kind::Pan);
}
static void center_is_written_before_a_newer_direction() {
  State s(stop(),driveNeutral(),cameraNeutral());Writer w;boot(s,w);
  submit(s,both(),1);submit(s,lookA(),2);assert(s.submit(lookB(),4,3).replaced==1);
  pump(s,w,4);assert(w.sent.back().kind==Kind::Both && s.metrics().camera_intent);
  pump(s,w,5);assert(w.sent.back().kind==Kind::CameraLatest && s.metrics().camera_written);
  pump(s,w,3+camera_intent_wire::LeaseMs);assert(w.sent.back().kind==Kind::CameraNeutral);
}
static void single_argument_diagnostics_compatibility() {
  State s(stop());Writer w;boot(s,w);
  submit(s,bodyDrive(),1);pump(s,w,2);
  submit(s,lookA(),3);pump(s,w,4);
  pump(s,w,503);
  assert(w.sent.back().kind==Kind::CameraNeutral);
  assert(!strcmp(w.sent.back().bytes,cameraNeutral().bytes));
  pump(s,w,701);
  assert(w.sent.back().kind==Kind::DriveNeutral);
  assert(!strcmp(w.sent.back().bytes,driveNeutral().bytes));
}
int main() { center_is_written_before_a_newer_direction(); single_argument_diagnostics_compatibility(); camera_absolute_survives_old_direction_lease(); camera_and_drive_domains(); camera_lease_independence(); normal_targets(); normal_neutral_and_session_close(); ordinary_timing(); mixed_workload(); heading_hint_is_a_target_not_a_mode(); body_intent_is_latest_target(); }
