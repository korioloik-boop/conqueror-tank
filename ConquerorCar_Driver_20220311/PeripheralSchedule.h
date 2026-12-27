#ifndef PERIPHERAL_SCHEDULE_H
#define PERIPHERAL_SCHEDULE_H

#include <stdint.h>

namespace peripheral {

// One sample when due; never perform a burst of catch-up work after a delay.
struct Periodic {
  uint32_t last = 0;
  bool started = false;
  bool due(uint32_t now, uint16_t period) {
    if (started && uint32_t(now - last) < period) return false;
    started = true;
    last = now;
    return true;
  }
};

// Preserve the original 250-sample confirmation and recovery threshold.
// A good sample resets the count: low samples must actually be consecutive.
struct BatteryLow {
  uint8_t count = 0;
  bool sample(bool low) {
    if (!low) count = 0;
    else if (count < 250) ++count;
    return count == 250;
  }
};

// Existing low-battery standby red/black phase (30 ms each), without sleeps.
inline bool standbyRed(uint32_t phaseMs) {
  return ((phaseMs - 500) / 30) % 2 == 0;
}

// Echo timestamps are recorded by a pin-change ISR. Main-loop callers access
// the volatile object with interrupts briefly masked; this class does no I/O.
struct EchoCapture {
  enum Phase : uint8_t { Idle, Rising, Falling, Complete };
  static constexpr uint16_t WindowUs = 12000;
  Phase phase = Idle;
  uint32_t start = 0, rise = 0;
  uint16_t width = 0;

  bool busy() const volatile { return phase != Idle; }

  void begin(uint32_t now) volatile {
    start = now;
    phase = Rising;
  }
  void edge(bool high, uint32_t now) volatile {
    if (uint32_t(now - start) >= WindowUs) return;
    if (phase == Rising && high) {
      rise = now;
      phase = Falling;
    } else if (phase == Falling && !high) {
      width = uint16_t(now - rise);
      phase = Complete;
    }
  }
  bool take(uint32_t now, uint16_t &cm) volatile {
    if (phase == Idle) return false;
    if (phase != Complete && uint32_t(now - start) < WindowUs) return false;
    const uint16_t measured = phase == Complete ? width / 58 : 0;
    cm = measured > 0 && measured <= 150 ? measured : 150;
    phase = Idle;
    return true;
  }
};

} // namespace peripheral
#endif
