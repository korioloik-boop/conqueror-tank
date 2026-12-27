#pragma once
#include <stdint.h>

// Servo pulse destinations, not measured angles (no position feedback).
// Adjust calibrated limits for the mount, never beyond 0..180 degrees.
namespace camera_motion {
constexpr uint8_t PanMin = 0, PanMax = 180, TiltMin = 30, TiltMax = 110;
// 50 position units/degree, one update per 20 ms.
// 45 units/tick = exactly 45 deg/s; 8 units/tick/tick = 400 deg/s^2.
constexpr int16_t Scale = 50;
constexpr int8_t Speed = 45, Accel = 8;
constexpr uint8_t PeriodMs = 20;
static_assert(PanMin <= 90 && PanMax >= 90 && PanMax <= 180 &&
              TiltMin <= 90 && TiltMax >= 90 && TiltMax <= 180, "calibration includes center");
static_assert(Accel > 0 && Speed >= Accel && Speed <= 100, "motion arithmetic bounds");

struct Axis {
  Axis(uint8_t min, uint8_t max) : lo(min), hi(max) {}
  const uint8_t lo, hi;
  uint8_t target = 90;
  int16_t position = 90 * Scale;
  int8_t velocity = 0;

  void set(int16_t degrees) {
    target = degrees < lo ? lo : (degrees > hi ? hi : degrees);
  }
  void begin(int16_t degrees) {
    set(degrees); position = target * Scale; velocity = 0;
  }
  uint16_t pulse(uint16_t minUs, uint16_t maxUs) const {
    // Interpolate sub-degree positions; do not quantize to integer angles.
    return minUs + (uint32_t(position) * (maxUs - minUs)) / (180 * Scale);
  }

  // Movement required to take a step at speed v and then decelerate
  // by Accel each tick to zero. v is positive and at most Speed.
  static int16_t stoppingDistance(int16_t v) {
    const int16_t n = (v + Accel - 1) / Accel;
    return n * v - Accel * n * (n - 1) / 2;
  }
  void step() {
    const int16_t error = target * Scale - position;
    if (!error && !velocity) return;
    const int8_t dir = error < 0 ? -1 : 1;
    int16_t v = dir * velocity;
    if (v < 0) {
      // Retargeted behind us; first come to rest, then reverse.
      v += Accel;
      if (v > 0) v = 0;
    } else {
      const int16_t minV = v > Accel ? v - Accel : 0;
      v += Accel;
      if (v > Speed) v = Speed;
      const int16_t distance = dir * error;
      // Try the largest acceleration-safe step that leaves enough braking
      // room. An abrupt retarget inside current braking distance cannot be
      // reached immediately; brake at the configured rate and approach again.
      while (v > minV && stoppingDistance(v) > distance) --v;
    }
    velocity = dir * v;
    position += velocity;
    // Defensive hard mechanical bounds, including an unexpected state.
    if (position < lo * Scale) { position = lo * Scale; velocity = 0; }
    if (position > hi * Scale) { position = hi * Scale; velocity = 0; }
  }
};

struct PanTilt {
  Axis pan{PanMin, PanMax};
  Axis tilt{TiltMin, TiltMax};
  uint32_t last = 0;
  void begin(int16_t angle, uint32_t now) {
    pan.begin(angle); tilt.begin(angle); last = now;
  }
  void set(uint8_t id, int16_t angle) {
    if (id == 1 || id == 3) pan.set(angle);
    if (id == 2 || id == 3) tilt.set(angle);
  }
  void nudge(uint8_t command) {
    // N106 retains its historical 10 degree increments and axis signs.
    switch (command) {
      case 1: tilt.set(tilt.target - 10); break;
      case 2: tilt.set(tilt.target + 10); break;
      case 3: pan.set(pan.target + 10); break;
      case 4: pan.set(pan.target - 10); break;
      case 5: set(3, 90); break;
    }
  }
  bool update(uint32_t now) {
    if (now - last < PeriodMs) return false;
    last = now;
    // Never replay missed ticks after a slow sensor/serial iteration.
    pan.step(); tilt.step();
    return true;
  }
};
}
