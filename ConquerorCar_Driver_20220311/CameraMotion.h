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
// Independent, short renewable directional lease (ESP/browser use 500/150 ms).
constexpr uint16_t IntentTtlMs = 600;
inline bool validIntent(int16_t pan, int16_t tilt) {
  return pan >= -1 && pan <= 1 && tilt >= -1 && tilt <= 1;
}
static_assert(PanMin <= 90 && PanMax >= 90 && PanMax <= 180 &&
              TiltMin <= 90 && TiltMax >= 90 && TiltMax <= 180, "calibration includes center");
static_assert(Accel > 0 && Speed >= Accel && Speed <= 100, "motion arithmetic bounds");

struct Axis {
  Axis(uint8_t min, uint8_t max) : lo(min), hi(max) {}
  const uint8_t lo, hi;
  uint8_t target = 90;
  int16_t goal = 90 * Scale; // exact fixed-point hold/absolute destination
  int16_t position = 90 * Scale;
  int8_t velocity = 0;

  void set(int16_t degrees) {
    target = degrees < lo ? lo : (degrees > hi ? hi : degrees);
    goal = target * Scale;
  }
  void begin(int16_t degrees) {
    set(degrees); position = goal; velocity = 0;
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
  // Direction means travel toward a calibrated endpoint, not a series of
  // browser waypoints. Neutral chooses the exact braking endpoint, retaining
  // the existing acceleration bound and attached-servo hold.
  void hold() {
    const int16_t speed = velocity < 0 ? -velocity : velocity;
    const int16_t distance = stoppingDistance(speed > Accel ? speed - Accel : 0);
    const int16_t destination = position + (velocity < 0 ? -distance : distance);
    goal = destination < lo * Scale ? lo * Scale : (destination > hi * Scale ? hi * Scale : destination);
    target = uint8_t((goal + Scale / 2) / Scale); // legacy relative-command reference only
  }
  void direction(int8_t dir) {
    if (dir) set(dir > 0 ? hi : lo);
    else hold();
  }
  void step() {
    const int16_t error = goal - position;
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
  uint32_t last = 0, lastIntent = 0;
  bool panDirectional = false, tiltDirectional = false;
  bool directional() const { return panDirectional || tiltDirectional; }
  void begin(int16_t angle, uint32_t now) {
    pan.begin(angle); tilt.begin(angle); last = now;
    panDirectional = tiltDirectional = false;
  }
  void stopDirectional() {
    direct(pan, panDirectional, 0); direct(tilt, tiltDirectional, 0);
  }
  // A zero only ends a direction this axis was following. A finite N5/N106
  // move (for example Center) on the other axis keeps going to its target.
  static void direct(Axis& axis, bool& active, int8_t dir) {
    if (dir || active) axis.direction(dir);
    active = dir != 0;
  }
  void manual(int8_t p, int8_t t, uint32_t now) {
    if (!validIntent(p,t)) return;
    if (!p && !t) { stopDirectional(); return; }
    lastIntent = now;
    direct(pan, panDirectional, p); direct(tilt, tiltDirectional, t);
  }
  void set(uint8_t id, int16_t angle) {
    if (id < 1 || id > 3) return;
    stopDirectional(); // explicit positions replace two-axis directional mode
    if (id == 1 || id == 3) pan.set(angle);
    if (id == 2 || id == 3) tilt.set(angle);
  }
  void nudge(uint8_t command) {
    // N106 retains its historical 10 degree increments and axis signs.
    if (command < 1 || command > 5) return;
    stopDirectional();
    switch (command) {
      case 1: tilt.set(tilt.target - 10); break;
      case 2: tilt.set(tilt.target + 10); break;
      case 3: pan.set(pan.target + 10); break;
      case 4: pan.set(pan.target - 10); break;
      case 5: set(3, 90); break;
    }
  }
  bool update(uint32_t now) {
    if (directional() && uint32_t(now - lastIntent) >= IntentTtlMs) stopDirectional();
    if (now - last < PeriodMs) return false;
    last = now;
    // Never replay missed ticks after a slow sensor/serial iteration.
    pan.step(); tilt.step();
    return true;
  }
};
}
