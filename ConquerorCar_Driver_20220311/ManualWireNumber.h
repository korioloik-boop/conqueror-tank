#pragma once
#include <stdint.h>

// JSON has one number type. ESP cJSON admits whole-valued numbers; the
// AVR parser distinguishes integer and floating notation. Read either
// numeric representation without truncating fractions, booleans or strings.
// AVR floats have limited precision; ESP performs the exact wire-range check.
namespace manual_wire {
template<class Variant>
inline bool readBoundedInt(Variant field, int16_t lo, int16_t hi, int16_t& out) {
  if (!field.template is<float>()) return false;
  const float v = field.template as<float>();
  if (!(v >= lo && v <= hi)) return false;
  const int16_t integer = int16_t(v);
  if (v != integer) return false;
  out = integer;
  return true;
}
}
