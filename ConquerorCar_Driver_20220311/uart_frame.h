// Framing shared by the UNO and ESP32 firmware. Edit protocol/uart_frame.h,
// then run tools/gen_protocol.py; the copies in the sketches are generated.
// An include guard rather than #pragma once: host tests include both copies.
#ifndef CONQUEROR_UART_FRAME_H
#define CONQUEROR_UART_FRAME_H
#include <stddef.h>
#include <stdint.h>

// On the wire: 0x00, COBS(message, CRC-16 low, CRC-16 high), 0x00.
// COBS removes every zero byte, so 0x00 only ever separates frames. The one in
// front drops noise and the rest of a damaged frame. Without it they would also
// destroy this frame, which can be a release that is sent only once.
namespace uart_frame {
constexpr uint8_t MaxBody = 12;                // largest message, bytes
constexpr uint8_t MaxCoded = MaxBody + 2 + 1;  // CRC and one COBS byte
constexpr uint8_t MaxWire = MaxCoded + 2;      // and both 0x00 delimiters

// The one text command left on this UART. It is what every firmware since the
// stock one understands, so STOP works even between mismatched boards.
constexpr char StopText[] = "{\"N\":100}";

inline uint16_t crc16(const uint8_t* data, uint8_t n) { // CCITT, 0x1021
  uint16_t crc = 0xffff;
  while (n--) {
    crc ^= uint16_t(uint16_t(*data++) << 8);
    for (uint8_t bit = 0; bit < 8; ++bit)
      crc = crc & 0x8000 ? uint16_t(uint16_t(crc << 1) ^ 0x1021) : uint16_t(crc << 1);
  }
  return crc;
}

// Returns the number of wire bytes including the delimiters, 0 if too long.
inline uint8_t encode(const uint8_t* body, uint8_t n, uint8_t (&wire)[MaxWire]) {
  if (!n || n > MaxBody) return 0;
  const uint16_t crc = crc16(body, n);
  wire[0] = 0;
  uint8_t mark = 1, out = 2;
  for (uint8_t i = 0; i < n + 2; ++i) {
    const uint8_t c = i < n ? body[i] : i == n ? uint8_t(crc) : uint8_t(crc >> 8);
    if (c) {
      wire[out++] = c;
    } else {
      wire[mark] = uint8_t(out - mark);
      mark = out++;
    }
  }
  wire[mark] = uint8_t(out - mark);
  wire[out++] = 0;
  return out;
}

// Decodes in place, without the delimiter. Returns the message length, or 0
// for anything malformed. The message then starts at coded[0].
inline uint8_t decode(uint8_t* coded, uint8_t n) {
  if (n < 4 || n > MaxCoded) return 0;
  uint8_t in = 0, out = 0;
  while (in < n) {
    const uint8_t code = coded[in++];
    if (!code || code - 1 > n - in) return 0;
    for (uint8_t i = 1; i < code; ++i) coded[out++] = coded[in++];
    if (in < n) coded[out++] = 0;
  }
  out = uint8_t(out - 2);
  const uint16_t crc = uint16_t(coded[out] | uint16_t(coded[out + 1]) << 8);
  return crc16(coded, out) == crc ? out : 0;
}

// Collects wire bytes up to a delimiter.
class Collector {
public:
  // Length of a valid message now at body(), else 0.
  uint8_t feed(uint8_t c) {
    if (c) {
      if (used_ < sizeof(bytes_)) bytes_[used_++] = c;
      else overflow_ = true;
      return 0;
    }
    const uint8_t n = overflow_ ? 0 : decode(bytes_, used_);
    clear();
    return n;
  }
  void clear() { used_ = 0; overflow_ = false; }
  uint8_t* body() { return bytes_; }
private:
  uint8_t bytes_[MaxCoded];
  uint8_t used_ = 0;
  bool overflow_ = false;
};
}
#endif
