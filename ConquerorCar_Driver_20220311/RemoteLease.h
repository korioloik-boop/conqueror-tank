#pragma once
#include <stdint.h>

// Monotonic unsigned arithmetic works across millis() rollover.
class RemoteLease {
 public:
  static constexpr uint32_t ttl_ms = 1800;
  bool active = false;
  uint32_t last = 0;
  void arm(uint32_t now) { active = true; last = now; }
  void clear() { active = false; }
  bool expired(uint32_t now) const { return active && (uint32_t)(now - last) >= ttl_ms; }
  bool refresh(uint32_t now) {
    if (!active || expired(now)) return false;
    last = now; return true;
  }
};
