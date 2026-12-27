#include "../esp32-cam-sta/video_metrics.h"
#include <initializer_list>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>

using namespace video_diag;
static void check() {
  Metrics m;
  assert(m.last_capture_us == -1 && m.last_sent_us == -1);
  m.acquire(41, 4096, 1000000, 1007000, 1016000);
  assert(m.captured == 1 && m.sent == 0 && m.acquired_age.buckets[0] == 1);
  m.finish(false, 41, 4096, 1000000, 1016100, 1033200);
  assert(m.send_fail == 1 && m.sent_bytes == 0 && m.last_sent_us == -1);
  m.acquire(42, 5678, 2000000, 2000100, 2001000);
  m.finish(true, 42, 5678, 2000000, 2001200, 2250001);
  assert(m.last_sent_seq == 42 && m.sent_age.buckets[5] == 1 && m.sent_age.buckets[0] == 0);
  assert(m.capture_call.sum_us == 9900 && m.capture_call.max_us == 9000);
  assert(m.send_call.sum_us == 17100 + 248801 && m.send_call.last_us == 248801);
  assert(m.captured == 2 && m.sent == 1 && m.sent_bytes == 5678 && m.jpeg_bytes == 9774);
  Age a; int64_t t = INT64_C(4500000000); // beyond micros()'s 32-bit rollover
  for (int d : {16000, 33000, 67000, 125000, 250000, 250001}) a.add(t,t+d);
  for (auto v : a.buckets) assert(v == 1);
  a.add(-1,t); a.add(t+1,t); assert(a.unknown == 2);
}
// Keep each iteration observable without paying for I/O, locks or frame copies.
// This deliberately measures arithmetic only: it is not an MCU timing estimate.
static volatile uint64_t sink;
int main(int argc, char **argv) {
  check();
  if (argc>1 && std::strcmp(argv[1],"--bench")==0) {
    Metrics m; const unsigned n=1000000;
    auto t=std::chrono::steady_clock::now();
    for (unsigned i=0;i<n;++i) {
      int64_t stamp = int64_t(i)*40000;
      uint32_t bytes = 40000 + unsigned(sink % 8192);
      int64_t acq = stamp+20000+(bytes%1700), done=acq+(bytes%30000);
      m.acquire(i,bytes,stamp,acq-500,acq); m.finish(true,i,bytes,stamp,acq,done);
      sink = m.sent_bytes + m.acquired_age.buckets[1] + m.sent_age.buckets[2] + m.send_call.sum_us;
    }
    const double ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-t).count()/n;
    std::printf("bookkeeping only %.1f ns/frame, stats %zu bytes\n",ns,sizeof(Metrics));
  }
}
