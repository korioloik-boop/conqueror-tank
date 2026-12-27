#pragma once
#include <stdint.h>
#include <stddef.h>

enum Shape : uint8_t { HEADER, SCALAR, PAIR, QUAD, TIMED, READING, SHAPE_COUNT };
struct Record {
    uint8_t tag, kind, a;
    int16_t b;
    uint8_t c, d;
    uint32_t duration;
    uint16_t value;
};

// Sizes are for this *data-only* experiment, not a robot protocol.
constexpr size_t capacity = CODEC == 1 ? 96 : 12;
size_t encode(Shape s, const Record& r, uint8_t* out);
bool decode(Shape s, uint8_t* input, size_t n, Record& r);
