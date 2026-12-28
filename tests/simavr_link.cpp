// Lets the C simulator tests speak in public JSON commands and text replies:
// both go through the production ESP32 code to and from the simulated UNO.
#include "uno_link_host.h"
#include "simavr_link.h"
#include <cstdio>

static uno_link::Tags tags;
static uno_link::Link link_;

unsigned link_encode(const char* json, unsigned char* wire) {
  const auto f = uno_link::command(FlatJson{json}, tags, true);
  if (f.kind == command_dispatch::Kind::Invalid) {
    printf("ESP32 rejects %s\n", json);
    return 0;
  }
  memcpy(wire, f.bytes, f.len);
  return f.len;
}
unsigned link_decode(unsigned char c, char* text, unsigned size) {
  return unsigned(link_.feed(c, 0, tags, text, size));
}
unsigned link_probe(unsigned number, unsigned char* wire) {
  uno_link::Link asking;
  command_dispatch::Frame f;
  asking.probe(0, f);
  uint32_t now = 0;
  for (unsigned i = 0; i <= number; ++i) {
    now += uno_link::Link::ProbeMs;
    if (!asking.probe(now, f)) return 0;
    asking.probed(now);
  }
  memcpy(wire, f.bytes, f.len);
  return f.len;
}
const char* link_peer() { return uno_link::name(link_.peer()); }
unsigned link_other_version(unsigned char* wire) {
  UartArcade m = {UARTPROTOCOL_VERSION + 1, UART_OP_ARCADE, 0, 1000, 0, false};
  unsigned char body[BYTES_LENGTH_UART_ARCADE] = {};
  uint8_t coded[uart_frame::MaxWire];
  EncodeUartArcade(&m, body);
  const unsigned n = uart_frame::encode(body, sizeof(body), coded);
  memcpy(wire, coded, n);
  return n;
}
