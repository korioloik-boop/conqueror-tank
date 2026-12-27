#pragma once
#include <stdint.h>

namespace camera_intent_wire {
constexpr uint8_t Opcode = 123;
constexpr uint16_t LeaseMs = 500;
enum class Kind : uint8_t { Invalid, Neutral, Direction };
inline Kind classify(bool fieldsAreIntegers, int32_t pan, int32_t tilt) {
  if (!fieldsAreIntegers || pan < -1 || pan > 1 || tilt < -1 || tilt > 1)
    return Kind::Invalid;
  return pan || tilt ? Kind::Direction : Kind::Neutral;
}
} // namespace camera_intent_wire
