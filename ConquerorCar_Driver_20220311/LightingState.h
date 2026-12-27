#pragma once
#include <stdint.h>

// Explicit RGB command state is independent of drive mode, camera and lease.
// Keep the original N7 duration convention: zero means no time limit.
struct LightingState {
  bool active = false;
  uint8_t sequence = 0, red = 0, green = 0, blue = 0;
  uint32_t started = 0, duration = 0;

  void request(uint8_t seq, uint8_t r, uint8_t g, uint8_t b,
               uint32_t now, uint32_t ms) {
    sequence = seq; red = r; green = g; blue = b;
    started = now; duration = ms; active = true;
  }

  // Match the existing strictly-greater-than expiry and use wrap-safe time.
  // A completion is reported only once, even if the main loop runs late.
  bool expire(uint32_t now) {
    if (!active || duration == 0 || uint32_t(now - started) <= duration) return false;
    clear();
    return true;
  }

  void clear() { active = false; duration = 0; }
};
