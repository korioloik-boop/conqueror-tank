#pragma once
#include <stdint.h>
#include "uart_frame.h"
#include "uart_link_bp.h"

// Receive side of the ESP32 link. No I/O and no motion policy here.
class UartReceiver {
public:
  enum Event : uint8_t {
    None,
    Message,   // a valid message of our protocol version is at body()
    WrongPeer, // the other board runs firmware with another protocol
    Stop       // the text STOP, see uart_frame::StopText
  };

  Event feed(uint8_t c) {
    // The text STOP is looked for in every byte, independently of framing, so
    // it is honoured even when the rest of the stream makes no sense to us.
    if (stopText(c)) {
      collector_.clear();
      text_ = 0;
      return Stop;
    }
    const bool jsonEnd = legacyText(c);
    length_ = collector_.feed(c);
    if (length_)
      return (body()[0] & 7) == UARTPROTOCOL_VERSION ? Message : WrongPeer;
    return jsonEnd ? WrongPeer : None;
  }
  // True if the last WrongPeer was JSON text rather than a binary message.
  bool peerSpeaksText() const { return !length_; }
  uint8_t* body() { return collector_.body(); }
  uint8_t length() const { return length_; }
  uint8_t op() { return body()[0] >> 3; }

private:
  // Matches "N":100 and "N":110 anywhere in an object, up to the next field
  // or the closing brace. Older ESP32 firmware may put H first and may
  // forward spaces typed by a person.
  bool stopText(uint8_t c) {
    static constexpr uint8_t Complete = 7;
    if (c == ' ') return false;
    if (matched_ == Complete) {
      matched_ = c == '"';
      return c == '}' || c == ',';
    }
    const char expected = matched_ == 0 || matched_ == 2 ? '"' : matched_ == 1 ? 'N'
                        : matched_ == 3 ? ':' : matched_ == 4 ? '1' : '0';
    if (c == expected || (matched_ == 5 && c == '1')) ++matched_;
    else matched_ = c == '"';
    return false;
  }
  // True at the end of {"..."}: a command of the former JSON protocol.
  bool legacyText(uint8_t c) {
    if (c == '{') text_ = 1;
    else if (!c) text_ = 0;
    else if (text_ == 1) text_ = c == '"' ? 2 : 0;
    else if (text_ == 2 && c == '}') { text_ = 0; return true; }
    return false;
  }

  uart_frame::Collector collector_;
  uint8_t length_ = 0, matched_ = 0, text_ = 0;
};
