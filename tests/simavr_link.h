#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// Encodes one JSON command, returns the number of bytes for the UNO's UART.
unsigned link_encode(const char *json, unsigned char *wire);
// Feeds one byte sent by the UNO, returns the length of a completed text reply.
unsigned link_decode(unsigned char c, char *text, unsigned size);
// The next firmware question of the ESP32 to a UNO that does not answer.
unsigned link_probe(unsigned number, unsigned char *wire);
// What the ESP32 concluded from the bytes given to link_decode().
const char *link_peer(void);
// A full-speed drive frame of a later protocol version.
unsigned link_other_version(unsigned char *wire);
#ifdef __cplusplus
}
#endif
