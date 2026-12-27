#pragma once
#include <mutex>
#include <stdint.h>
#include <string.h>

// The access key/private AP still authenticates requests. A random document
// ID correlates independent HTTP and stream sockets with the one control WS.
// It is not a replacement for authentication. No owner handoff while old
// control cleanup, MJPEG or an admitted HTTP operation still has a hold.
namespace operator_session {
constexpr int Legacy = -2;
constexpr int Nobody = -1;
constexpr unsigned IdLength = 32;
inline bool validId(const char* id) {
  if (!id || strlen(id) != IdLength) return false;
  for (unsigned i=0;i<IdLength;++i)
    if (!((id[i]>='0'&&id[i]<='9')||(id[i]>='a'&&id[i]<='f'))) return false;
  return true;
}
template<class Clock,class Mutex>
class State {
public:
  using Token=uint32_t;
  State(Clock& clk, Mutex& lock):clock_(clk),mutex_(lock){}
  Token openWeb(int fd,const char* sid) {
    Guard lock(mutex_);
    if (fd<0 || owner_!=Nobody || !validId(sid)) return 0;
    begin(fd); memcpy(id_,sid,sizeof(id_)); return generation_;
  }
  bool openLegacy() {
    Guard lock(mutex_);
    if(owner_!=Nobody)return false;
    begin(Legacy); return true;
  }
  Token legacyToken(){Guard lock(mutex_);return owner_==Legacy&&!closing_?generation_:0;}
  Token beginHttp(const char* sid) {
    Guard lock(mutex_);
    if(!matches(sid) || http_==UINT16_MAX)return 0;
    ++http_;return generation_;
  }
  void endHttp(Token t){Guard lock(mutex_);if(current(t)&&http_){--http_;releaseIfDrained();}}
  Token beginStream(const char* sid) {
    Guard lock(mutex_);
    if(!matches(sid)||stream_)return 0;
    stream_=true;return generation_;
  }
  bool streamLive(Token t){Guard lock(mutex_);return current(t)&&!closing_&&stream_;}
  void endStream(Token t){Guard lock(mutex_);if(current(t)&&stream_){stream_=false;releaseIfDrained();}}
  Token webToken(int fd){Guard lock(mutex_);return fd>=0&&fd==owner_&&!closing_?generation_:0;}
  Token webToken(){Guard lock(mutex_);return owner_>=0&&!closing_?generation_:0;}
  int webFd(Token t){Guard lock(mutex_);return current(t)&&!closing_&&owner_>=0?owner_:Nobody;}
  bool received(int fd) {
    Guard lock(mutex_);
    if(fd<0||fd!=owner_||closing_)return false;
    last_=clock_();return true;
  }
  // Start close before STOP/serial cleanup. The same close method also handles
  // a WS proactively marked as draining after its idle deadline.
  Token closingControl(int fd) {
    Guard lock(mutex_);
    if(fd==Nobody||fd!=owner_||controlClosed_)return 0;
    closing_=true;return generation_;
  }
  void controlClosed(Token t){
    Guard lock(mutex_);
    if(current(t)&&closing_){controlClosed_=true;releaseIfDrained();}
  }
  // Cross-task requests use the session token, never a descriptor sampled
  // outside this lock (the same integer FD can belong to a newer session).
  bool requestWebClose(Token t){
    Guard lock(mutex_);
    if(!current(t)||owner_<0||controlClosed_)return false;
    closing_=true;return true;
  }
  // Mark the idle control closed independently of the network sender task.
  // Its socket shutdown job is separately scheduled by the network worker.
  Token expireControl(uint32_t ttl){
    Guard lock(mutex_);
    if(owner_<0||controlClosed_||closing_||uint32_t(clock_()-last_)<ttl)return 0;
    closing_=true;return generation_;
  }
  // Only WS text activity renews the session, never HTTP or video. Reserve a
  // single generation-tagged shutdown job. Queue failure can be retried.
  Token expiredJob(uint32_t ttl) {
    Guard lock(mutex_);
    if(owner_<0||controlClosed_)return 0;
    if(!closing_ && uint32_t(clock_()-last_)>=ttl) closing_=true;
    if(!closing_||queued_)return 0;
    queued_=true;return generation_;
  }
  int closingFd(Token t){Guard lock(mutex_);return current(t)&&closing_&&!controlClosed_&&owner_>=0?owner_:Nobody;}
  void retryJob(Token t){Guard lock(mutex_);if(current(t))queued_=false;}
private:
  using Guard=std::lock_guard<Mutex>;
  void begin(int fd){
    if(++generation_==0)++generation_;
    owner_=fd;id_[0]=0;last_=clock_();
    closing_=controlClosed_=stream_=queued_=false;http_=0;
  }
  bool current(Token t)const{return t&&t==generation_&&owner_!=Nobody;}
  bool matches(const char* id)const{return owner_>=0&&!closing_&&id&&strcmp(id_,id)==0;}
  void releaseIfDrained(){
    if(closing_&&controlClosed_&&!stream_&&!http_){owner_=Nobody;id_[0]=0;}
  }
  Clock& clock_;Mutex& mutex_;
  int owner_=Nobody;
  char id_[IdLength+1]={};
  Token generation_=0;
  uint32_t last_=0;
  uint16_t http_=0;
  bool closing_=false,controlClosed_=false,stream_=false,queued_=false;
};
}
