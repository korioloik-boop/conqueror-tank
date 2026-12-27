#pragma once
#include <stdint.h>

// Pure bookkeeping. The adapter serializes mutations/snapshots; no allocation.
namespace video_diag {
struct Timing {
  uint64_t sum_us = 0, last_us = 0, max_us = 0;
  void add(uint64_t us) {
    sum_us += us; last_us = us;
    if (us > max_us) max_us = us;
  }
};
struct Age {
  // <=16, <=33, <=67, <=125, <=250, >250 ms; plus unknown timestamp.
  uint64_t buckets[6] = {}, unknown = 0;
  void add(int64_t start, int64_t end) {
    if (start < 0 || end < start) { ++unknown; return; }
    const uint64_t d = uint64_t(end) - uint64_t(start);
    ++buckets[d <= 16000 ? 0 : d <= 33000 ? 1 : d <= 67000 ? 2 :
              d <= 125000 ? 3 : d <= 250000 ? 4 : 5];
  }
};
struct Metrics {
  uint64_t captured = 0, sent = 0, capture_fail = 0, duplicate = 0, lock_miss = 0, send_fail = 0;
  uint64_t jpeg_bytes = 0, sent_bytes = 0;
  int64_t last_capture_us = -1, last_sent_us = -1;
  uint32_t last_seq = 0, last_sent_seq = 0;
  Timing capture_call, send_call;
  Age acquired_age, sent_age;
  void acquire(uint32_t seq, uint32_t bytes, int64_t stamp, int64_t begin, int64_t end) {
    ++captured; jpeg_bytes += bytes; last_seq = seq; last_capture_us = end;
    capture_call.add(uint64_t(end - begin)); acquired_age.add(stamp, end);
  }
  void finish(bool ok, uint32_t seq, uint32_t bytes, int64_t stamp, int64_t begin, int64_t end) {
    send_call.add(uint64_t(end - begin));
    if (!ok) { ++send_fail; return; }
    ++sent; sent_bytes += bytes; last_sent_seq = seq; last_sent_us = end;
    sent_age.add(stamp, end);
  }
};
}
