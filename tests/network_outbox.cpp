#include "../esp32-cam-sta/network_outbox.h"
#include <cassert>
#include <mutex>
#include <cstring>

struct Clock { uint32_t now=0;uint32_t operator()()const{return now;} };
using namespace network_outbox;
int main(){
  Clock clock;std::mutex lock;
  State<Clock,std::mutex> q(clock,lock);Message m;
  q.publish("x",1);assert(!q.reserveWebJob()&&q.snapshot().depth==0);
  q.open(1,Channel::web);
  for(unsigned i=0;i<5;++i){char c=char('a'+i);q.publish(&c,1);}
  auto s=q.snapshot();assert(s.depth==4&&s.high_water==4&&s.dropped_full==1);
  assert(q.publishStatus(1,"ok",2)&&q.publishStatus(1,"busy",4));
  assert(q.snapshot().depth==6&&q.snapshot().high_water==6);
  assert(q.reserveWebJob()==1&&!q.reserveWebJob());
  assert(q.takeWeb(1,m)&&m.status&&m.length==2&&!memcmp(m.bytes,"ok",2));
  q.completed(Outcome::sent);q.finishWebJob(1);
  assert(q.reserveWebJob()==1&&q.takeWeb(1,m)&&m.status&&!memcmp(m.bytes,"busy",4));
  q.finishWebJob(1);
  for(char expect='b';expect<='e';++expect){
    assert(q.reserveWebJob()==1&&q.takeWeb(1,m)&&!m.status&&m.bytes[0]==expect);
    q.completed(Outcome::sent);q.finishWebJob(1);
  }
  assert(!q.reserveWebJob()&&q.snapshot().sent==5);
  // Ordinary publication/delivery does not renew liveness or claim command
  // admission. Current-session receive/admission ages are independent.
  clock.now=100;q.received(1);q.command(1,true);
  clock.now=180;q.command(1,false);
  clock.now=200;q.publish("sensor",6);
  s=q.snapshot();
  assert(s.rx==1&&s.accepted==1&&s.rejected==1);
  assert(s.rx_age_ms==100&&s.accept_age_ms==100&&s.reject_age_ms==20);
  assert(q.reserveWebJob()==1);
  q.close(1);
  q.open(2,Channel::web);
  q.publishFor(1,"old partial",11);assert(q.snapshot().depth==0);
  q.publishFor(q.generation(),"new",3);
  assert(!q.reserveWebJob()&&!q.takeWeb(1,m)); // one outstanding job across generations
  q.finishWebJob(1);
  assert(q.reserveWebJob()==2&&q.takeWeb(2,m)&&m.generation==2&&!memcmp(m.bytes,"new",3));
  q.finishWebJob(2);
  assert(!q.publishStatus(1,"late",4)); // stale callback cannot close or tag the next owner
  assert(q.snapshot().rx_age_ms==-1&&q.snapshot().accepted==0);
  for(unsigned i=0;i<StatusSlots;++i)assert(q.publishStatus(2,"status",6));
  assert(!q.publishStatus(2,"overflow",8)&&q.closeRequested()==2);
  assert(q.snapshot().depth==0&&q.snapshot().status_full==1&&!q.reserveWebJob());
  q.close(2);q.open(3,Channel::legacy);
  q.publish("legacy",6);
  assert(!q.reserveWebJob()&&!q.takeLegacy(2,m)&&q.takeLegacy(3,m));
  assert(m.length==6&&m.generation==3);
  assert(!q.publishStatus(3,"bad",3)); // legacy app keeps its original protocol
  q.close(3);q.open(4,Channel::web);q.publish("queued",6);
  assert(q.reserveWebJob()==4);q.postingFailed(4);assert(q.reserveWebJob()==4);
  q.finishWebJob(4);
  q.workerStack(1234);assert(q.snapshot().post_fail==1&&q.snapshot().worker_stack_min_bytes==1234);
  // Real bounded WS encoder, including boundary from two- to four-byte header.
  uint8_t wire[MaxPayload+4]={};
  m.length=125;memset(m.bytes,'z',sizeof(m.bytes));
  assert(webFrame(m,wire)==127&&wire[0]==0x81&&wire[1]==125&&wire[2]=='z');
  m.length=126;
  assert(webFrame(m,wire)==130&&wire[1]==126&&wire[2]==0&&wire[3]==126&&wire[4]=='z');
  m.length=200;assert(webFrame(m,wire)==204&&wire[3]==200);
  m.length=201;assert(!webFrame(m,wire));
}
