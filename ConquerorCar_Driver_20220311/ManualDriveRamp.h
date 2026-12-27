#pragma once
#include <stdint.h>

// Open-loop PWM ramp for ordinary manual control. No dynamic allocation.
// One bounded step per real 20 ms period; a late loop never catches up with
// a single large duty-cycle jump. Reverse requests first reach zero.
class ManualDriveRamp {
public:
  static constexpr uint8_t period_ms = 20;
  static constexpr uint8_t rise = 8, fall = 12;
  int16_t desired_a = 0, desired_b = 0;
  int16_t applied_a = 0, applied_b = 0;
  uint32_t last = 0;

  bool active() const { return desired_a || desired_b || applied_a || applied_b; }
  void stop() { desired_a = desired_b = applied_a = applied_b = 0; }

  // Inputs are signed PWM in [-255, 255]. Both zero is an immediate STOP,
  // not a request to coast through a deceleration ramp.
  void target(int16_t a, int16_t b, uint32_t now) {
    if (!a && !b) { stop(); return; }
    if (!active()) last = now;
    desired_a = a;
    desired_b = b;
  }

  bool tick(uint32_t now) {
    if (!active() || uint32_t(now - last) < period_ms) return false;
    last = now;
    int16_t a = step(applied_a, desired_a), b = step(applied_b, desired_b);
    bool changed = a != applied_a || b != applied_b;
    applied_a = a; applied_b = b;
    return changed;
  }

private:
  static int16_t step(int16_t current, int16_t target) {
    if (current < 0 && target > 0) target = 0;
    if (current > 0 && target < 0) target = 0;
    // At zero, direction can only be energized on a subsequent tick.
    const int16_t delta = target - current;
    const int16_t limit = (current >= 0 && delta > 0) ||
                          (current <= 0 && delta < 0) ? rise : fall;
    return current + (delta > limit ? limit : delta < -limit ? -limit : delta);
  }
};
