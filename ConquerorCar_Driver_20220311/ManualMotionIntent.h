#pragma once
#include <stdint.h>

// N122: signed, dimensionless forward and right-turn demand in permille.
// No physical speed/angle units, encoders or navigation. The only output is
// the pair of signed PWM targets consumed by the existing manual ramp.
namespace manual_motion {
constexpr int16_t Scale = 1000;
constexpr uint8_t MaxPWM = 255;

struct Tracks {
  int16_t a; // right track, forward positive
  int16_t b; // left track, forward positive
};

inline uint16_t magnitude(int16_t value) {
  return uint16_t(value < 0 ? -int32_t(value) : value);
}

inline bool valid(int32_t f, int32_t t) {
  return f >= -Scale && f <= Scale && t >= -Scale && t <= Scale;
}

// At permille resolution these are the inputs which round to zero PWM.
// Keep this bounded wire-level neutral contract identical in every adapter.
inline bool neutral(int16_t f, int16_t t) {
  return magnitude(f) <= 1 && magnitude(t) <= 1;
}

// Rounded radial magnitude, capped at Scale. Monotonic integer search with
// at most ten iterations, no floating-point or catch-up loop.
inline uint16_t radialMagnitude(uint32_t squared) {
  if (squared >= uint32_t(Scale) * Scale) return Scale;
  uint16_t lo = 0, hi = Scale;
  while (lo < hi) {
    const uint16_t mid = (lo + hi + 1) / 2;
    if (uint32_t(mid) * mid <= squared) lo = mid;
    else hi = mid - 1;
  }
  // Round sqrt to nearest integer using the midpoint between lo and lo+1.
  return uint16_t(lo + (squared - uint32_t(lo) * lo > lo));
}

inline int16_t target(int16_t value, uint16_t radius, uint32_t denominator) {
  // Largest numerator is 2000 * 1000 * 255; no 64-bit arithmetic needed.
  const uint32_t numerator = uint32_t(magnitude(value)) * radius * MaxPWM;
  const int16_t pwm = int16_t((numerator + denominator / 2) / denominator);
  return value < 0 ? -pwm : pwm;
}

// Existing #56 radial Arcade law: preserve the per-track ratio and maximum
// output determined by radial input strength. The browser only normalizes
// operator input; the UNO alone performs the paired track mixing.
inline Tracks mix(int16_t f, int16_t t) {
  if (!valid(f, t) || neutral(f, t)) return {0, 0};
  const uint16_t af = magnitude(f), at = magnitude(t);
  const uint16_t radius = radialMagnitude(uint32_t(af) * af + uint32_t(at) * at);
  const uint32_t denominator = uint32_t(af + at) * Scale;
  return { target(int16_t(f - t), radius, denominator),
           target(int16_t(f + t), radius, denominator) };
}

// Even if tiny steering happens to round both tracks to equal PWM, a
// nonzero turn demand is never eligible for heading assistance.
inline bool straight(int16_t f, int16_t t) {
  return valid(f, t) && !neutral(f, t) && t == 0;
}
} // namespace manual_motion
