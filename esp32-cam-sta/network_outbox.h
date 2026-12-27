#pragma once
#include <mutex>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Fixed, generation-tagged storage between the UART reader / command handler
// and network writer. Neither producer performs socket I/O or allocates.
namespace network_outbox {
enum class Channel : uint8_t { none, web, legacy };
enum class Outcome : uint8_t { sent, would_block, failed, stale };
constexpr size_t MaxPayload=200;
constexpr unsigned TelemetrySlots=4, StatusSlots=8;
struct Message {
  uint32_t generation=0;
  uint16_t length=0;
  bool status=false;
  char bytes[MaxPayload]={};
};
struct Snapshot {
  int64_t rx_age_ms=-1,accept_age_ms=-1,reject_age_ms=-1;
  uint32_t rx=0,accepted=0,rejected=0; // current admitted session only
  uint32_t enqueued=0,sent=0,dropped_full=0,dropped_closed=0,would_block=0,failed=0,status_full=0,post_fail=0;
  unsigned depth=0,high_water=0;
  uint32_t worker_stack_min_bytes=0;
};
template<unsigned N>
struct Ring {
  Message data[N]{};
  unsigned head=0,count=0;
  void clear(){head=count=0;}
  void discard(){if(count){head=(head+1)%N;--count;}}
  void put(uint32_t t,const char* text,size_t len,bool status){
    Message& m=data[(head+count)%N];
    m.generation=t;m.length=uint16_t(len);m.status=status;memcpy(m.bytes,text,len);++count;
  }
  bool pop(Message& m){
    if(!count)return false;
    m=data[head];discard();return true;
  }
};

template<class Clock,class Lock>
class State {
public:
  State(Clock& clk,Lock& lock):clock_(clk),mutex_(lock){}
  void open(uint32_t token,Channel channel){
    Guard lock(mutex_);
    if(!token || channel==Channel::none)return;
    discardPending();
    token_=token;channel_=channel;closing_=false;
    seenRx_=seenAccept_=seenReject_=false;
    totals_.rx=totals_.accepted=totals_.rejected=0;
    // Do NOT release a queued WS job here: it can still exist in HTTPD.
    // The old job will retire its own token before any new job is posted.
  }
  void close(uint32_t token){
    Guard lock(mutex_);
    if(token_!=token||!token)return;
    discardPending();token_=0;channel_=Channel::none;closing_=true;
  }
  uint32_t generation(){
    Guard lock(mutex_);return active(token_)?token_:0;
  }
  void publish(const char* bytes,size_t len){
    Guard lock(mutex_);
    if(active(token_))putTelemetry(bytes,len);
  }
  void publishFor(uint32_t token,const char* bytes,size_t len){
    Guard lock(mutex_);
    if(active(token))putTelemetry(bytes,len);
    else if(token)++totals_.dropped_closed;
  }
  // Admission/rejection notes are not discardable telemetry. If the bounded
  // priority ring is full request a fail-closed session, never silently hide
  // an essential rejection. Late events for a retired session are ignored.
  bool publishStatus(uint32_t token,const char* bytes,size_t len){
    Guard lock(mutex_);
    if(!active(token)||channel_!=Channel::web)return false;
    if(!bytes||!len||len>MaxPayload||status_.count==StatusSlots){
      ++totals_.status_full;closing_=true;discardPending();return false;
    }
    status_.put(token,bytes,len,true);++totals_.enqueued;peak();return true;
  }
  void received(uint32_t token){
    Guard lock(mutex_);if(!active(token))return;
    ++totals_.rx;seenRx_=true;rxAt_=clock_();
  }
  void command(uint32_t token,bool accepted){
    Guard lock(mutex_);if(!active(token))return;
    const auto now=clock_();
    if(accepted){++totals_.accepted;acceptAt_=now;seenAccept_=true;}
    else{++totals_.rejected;rejectAt_=now;seenReject_=true;}
  }
  uint32_t closeRequested(){
    Guard lock(mutex_);return closing_&&channel_==Channel::web?token_:0;
  }
  uint32_t reserveWebJob(){
    Guard lock(mutex_);
    if(!active(token_)||channel_!=Channel::web||job_||(!telemetry_.count&&!status_.count))return 0;
    job_=token_;return job_;
  }
  void postingFailed(uint32_t token){
    Guard lock(mutex_);if(job_==token&&token){job_=0;++totals_.post_fail;}
  }
  bool takeWeb(uint32_t token,Message& m){
    Guard lock(mutex_);
    if(job_!=token||!active(token)||channel_!=Channel::web)return false;
    return status_.pop(m)||telemetry_.pop(m);
  }
  void finishWebJob(uint32_t token){
    Guard lock(mutex_);if(job_==token&&token)job_=0;
  }
  bool takeLegacy(uint32_t token,Message& m){
    Guard lock(mutex_);return active(token)&&channel_==Channel::legacy&&telemetry_.pop(m);
  }
  void completed(Outcome result){
    Guard lock(mutex_);
    switch(result){
      case Outcome::sent:++totals_.sent;break;
      case Outcome::would_block:++totals_.would_block;break;
      case Outcome::failed:++totals_.failed;break;
      case Outcome::stale:++totals_.dropped_closed;break;
    }
  }
  void workerStack(uint32_t bytes){Guard lock(mutex_);totals_.worker_stack_min_bytes=bytes;}
  Snapshot snapshot(){
    Guard lock(mutex_);auto s=totals_;const uint32_t t=clock_();
    s.depth=telemetry_.count+status_.count;
    if(token_&&!closing_){
      if(seenRx_)s.rx_age_ms=uint32_t(t-rxAt_);
      if(seenAccept_)s.accept_age_ms=uint32_t(t-acceptAt_);
      if(seenReject_)s.reject_age_ms=uint32_t(t-rejectAt_);
    }
    return s;
  }
private:
  using Guard=std::lock_guard<Lock>;
  bool active(uint32_t t)const{return t&&token_==t&&!closing_;}
  void putTelemetry(const char* bytes,size_t len){
    if(!bytes||!len||len>MaxPayload)return;
    if(telemetry_.count==TelemetrySlots){telemetry_.discard();++totals_.dropped_full;}
    telemetry_.put(token_,bytes,len,false);++totals_.enqueued;peak();
  }
  void peak(){const unsigned n=telemetry_.count+status_.count;if(n>totals_.high_water)totals_.high_water=n;}
  void discardPending(){totals_.dropped_closed+=telemetry_.count+status_.count;telemetry_.clear();status_.clear();}
  Clock& clock_;Lock& mutex_;
  Ring<TelemetrySlots> telemetry_;
  Ring<StatusSlots> status_;
  Snapshot totals_{};
  uint32_t token_=0,job_=0,rxAt_=0,acceptAt_=0,rejectAt_=0;
  Channel channel_=Channel::none;
  bool closing_=true,seenRx_=false,seenAccept_=false,seenReject_=false;
};

// Serialize an unmasked, FIN text WebSocket frame into one bounded write.
// Socket owner supplies a whole send operation (no retry of a partial frame).
inline size_t webFrame(const Message& m,uint8_t (&wire)[MaxPayload+4]){
  if(!m.length||m.length>MaxPayload)return 0;
  wire[0]=0x81;
  size_t h=2;
  if(m.length<=125)wire[1]=uint8_t(m.length);
  else{wire[1]=126;wire[2]=uint8_t(m.length>>8);wire[3]=uint8_t(m.length);h=4;}
  memcpy(wire+h,m.bytes,m.length);return h+m.length;
}
}
