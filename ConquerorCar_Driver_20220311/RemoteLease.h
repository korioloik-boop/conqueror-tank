#pragma once
#include <stdint.h>

// Monotonic unsigned arithmetic works across millis() rollover.
class RemoteLease {
 public:
  static constexpr uint16_t ttl_ms = 1800;
  // Held manual driving. The ESP32 ends it 100 ms earlier if it still can.
  static constexpr uint16_t manual_ttl_ms = 800;
  bool active = false;
  uint16_t ttl = ttl_ms;
  uint32_t last = 0;
  void arm(uint32_t now, uint16_t for_ms = ttl_ms) { active = true; last = now; ttl = for_ms; }
  void clear() { active = false; }
  bool expired(uint32_t now) const { return active && (uint32_t)(now - last) >= ttl; }
  bool refresh(uint32_t now) {
    if (!active || expired(now)) return false;
    last = now; return true;
  }
};
