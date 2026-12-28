#pragma once
#include <stdint.h>

namespace manual_motion_wire {
constexpr uint8_t Opcode = 122;
constexpr int16_t Scale = 1000;
enum class Kind : uint8_t { Invalid, Neutral, Drive };

// Wire admission needs only numeric bounds and the canonical neutral
// threshold. The motor/PWM mixing policy is exclusively on the UNO.
inline Kind classify(bool fieldsAreIntegers, int32_t f, int32_t t) {
  if (!fieldsAreIntegers || f < -Scale || f > Scale || t < -Scale || t > Scale)
    return Kind::Invalid;
  if (f >= -1 && f <= 1 && t >= -1 && t <= 1) return Kind::Neutral;
  return Kind::Drive;
}
} // namespace manual_motion_wire
