#include "../esp32-cam-sta/operator_session.h"
#include <cassert>
#include <mutex>
struct Clock { uint32_t now=0;uint32_t operator()()const{return now;} };
int main(){
  using namespace operator_session;
  Clock clock;std::mutex lock;State<Clock,std::mutex> s(clock,lock);
  const char* a="11111111111111111111111111111111";
  const char* b="22222222222222222222222222222222";
  assert(!s.openWeb(7,"bad")&&!s.beginHttp(a)&&!s.beginStream(a));
  auto first=s.openWeb(7,a);assert(first && s.webFd(first)==7);
  assert(!s.openWeb(8,a)&&!s.openWeb(8,b)&&!s.openLegacy());
  assert(!s.beginHttp(b)&&!s.beginStream(b));
  auto stream=s.beginStream(a);auto http=s.beginHttp(a);
  assert(stream==first&&http==first&&s.streamLive(first));
  assert(!s.beginStream(a)&&s.webToken(7)==first&&s.received(7));
  auto close=s.closingControl(7);assert(close==first);
  assert(!s.streamLive(first)&&!s.beginHttp(a)&&!s.received(7));
  s.controlClosed(close);assert(!s.openWeb(9,b));
  s.endStream(first);assert(!s.openLegacy());
  s.endHttp(first);
  auto second=s.openWeb(7,b);assert(second&&second!=first);
  s.controlClosed(first);s.endStream(first);s.endHttp(first);assert(s.webFd(first)==Nobody&&s.webFd(second)==7);
  assert(!s.closingControl(8));
  assert(!s.requestWebClose(first)&&s.webFd(second)==7);
  // HTTP/video do not renew control presence. Retry a queued close only for
  // its generation. No elapsed rollover error at the 32-bit millis boundary.
  clock.now=5000;assert(s.received(7));clock.now=10999;assert(!s.expiredJob(6000));
  auto h=s.beginHttp(b);clock.now=11000;assert(s.expireControl(6000)==second);auto expired=s.expiredJob(6000);
  assert(expired==second&&!s.expiredJob(6000)&&s.closingFd(expired)==7);
  s.retryJob(expired);assert(s.expiredJob(6000)==expired);
  auto closing=s.closingControl(7);s.controlClosed(closing);
  assert(!s.openLegacy());s.endHttp(h);assert(s.openLegacy());
  assert(!s.openWeb(3,a)&&!s.beginHttp(a)&&!s.beginStream(a));
  auto legacy=s.closingControl(Legacy);assert(legacy);
  s.controlClosed(legacy);
  clock.now=UINT32_MAX-200;auto third=s.openWeb(14,a);assert(third);
  clock.now=150;assert(!s.expiredJob(6000));
  clock.now=5799;assert(s.expiredJob(6000)==third);
}
