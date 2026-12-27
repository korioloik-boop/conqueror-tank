#pragma once
#include <stdint.h>
class PilotLease {
 public:
  static constexpr int none = -1;
  int owner = none;
  uint32_t last = 0;
  bool expired(uint32_t now, uint32_t ttl) const {
    return owner != none && (uint32_t)(now - last) >= ttl;
  }
  bool acquire(int source, uint32_t now) {
    if (owner != none && owner != source) return false;
    owner = source; last = now; return true;
  }
  bool refresh(int source, uint32_t now, uint32_t ttl) {
    if (owner != source || expired(now, ttl)) return false;
    last = now; return true;
  }
  void clear() { owner = none; }
};
