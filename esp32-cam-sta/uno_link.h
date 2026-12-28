#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "camera_intent_wire.h"
#include "command_dispatch.h"
#include "manual_motion_wire.h"
#include "uart_frame.h"
#include "uart_link_bp.h"

// Translation between the public JSON/text interface and the binary UART
// messages of the UNO, plus the check that the UNO firmware matches ours.
// No I/O, clock or JSON library here, so host tests run this exact code.
namespace uno_link {
namespace cd = command_dispatch;

// The public H tag is free text, a UART message carries one byte instead.
// Equal tags share an id, so equal queries still produce equal frames and the
// dispatcher can coalesce them.
class Tags {
public:
  static constexpr uint8_t SlotBits = 5, Slots = 1 << SlotBits;
  // N2 and N7 are acknowledged when their time is over, possibly minutes
  // later. The latest one of each kind sent to the UNO is never evicted.
  enum class Hold : uint8_t { Drive, Light };

  uint8_t id(const char* text) {
    uint8_t slot = Slots;
    for (uint8_t i = 0; i < Slots && slot == Slots; ++i)
      if (used_[i] && !strcmp(text_[i], text)) slot = i;
    if (slot == Slots) {
      for (uint8_t i = 0; i < Slots; ++i)
        if (i != held_[0] && i != held_[1] && (slot == Slots || used_[i] < used_[slot])) slot = i;
      snprintf(text_[slot], sizeof(text_[slot]), "%s", text);
    }
    used_[slot] = ++clock_;
    return slot;
  }
  // The same id with a changing number in its unused upper bits. The UNO
  // returns the id unchanged, so its OK names one particular drive target.
  uint8_t numbered(const char* text) {
    if (++number_ > 7) number_ = 1;
    return uint8_t(id(text) | number_ << SlotBits);
  }
  void hold(Hold kind, uint8_t id) { held_[uint8_t(kind)] = id; }
  const char* text(uint8_t id) const {
    id &= Slots - 1;
    return used_[id] ? text_[id] : nullptr;
  }
private:
  char text_[Slots][cd::MaxPayload + 1] = {};
  uint32_t used_[Slots] = {};
  uint32_t clock_ = 0;
  uint8_t number_ = 0;
  uint8_t held_[2] = {Slots, Slots};
};

inline cd::Frame stopFrame(uint8_t opcode = 100) {
  // Text plus a delimiter: understood by every UNO firmware, see uart_frame.h.
  cd::Frame f;
  f.assign(cd::Kind::Stop, opcode, uart_frame::StopText, sizeof(uart_frame::StopText));
  return f;
}
template<class Message>
cd::Frame frame(cd::Kind kind, uint8_t opcode, Message m,
                int (*encode)(Message*, unsigned char*), uint8_t size) {
  uint8_t body[uart_frame::MaxBody] = {}, wire[uart_frame::MaxWire];
  cd::Frame f;
  if (size > sizeof(body)) return f;
  encode(&m, body);
  f.assign(kind, opcode, reinterpret_cast<const char*>(wire), uart_frame::encode(body, size, wire));
  return f;
}
// UNO_FRAME(kind, public N, Name, SIZE, fields after the version...)
#define UNO_FRAME(kind, opcode, Name, SIZE, ...) \
  ::uno_link::frame<Uart##Name>(kind, opcode, {UARTPROTOCOL_VERSION, __VA_ARGS__}, \
                                EncodeUart##Name, BYTES_LENGTH_UART_##SIZE)

inline cd::Frame driveNeutralFrame() {
  return UNO_FRAME(cd::Kind::DriveNeutral, manual_motion_wire::Opcode, Arcade, ARCADE,
                   UART_OP_ARCADE, 0, 0, 0, false);
}
inline cd::Frame cameraNeutralFrame() {
  return UNO_FRAME(cd::Kind::CameraNeutral, camera_intent_wire::Opcode, Camera, CAMERA,
                   UART_OP_CAMERA, 0, 0);
}

// A JSON member as seen by command(). Absent and null are the same thing.
struct Field {
  bool present = false, number = false;
  double value = 0;
  bool whole(double lo, double hi) const {
    return number && value >= lo && value <= hi && value == floor(value);
  }
};

// Reads the loosely checked fields of the stock commands the way the UNO did
// while it parsed JSON itself: missing or out of range is 0, fractions are
// cut. The generated encoder would silently drop the upper bits instead.
template<class Doc>
class Stock {
public:
  explicit Stock(const Doc& doc) : doc_(doc) {}
  uint8_t byte(const char* key) { return uint8_t(read(key, UINT8_MAX)); }
  uint32_t duration() { return read("T", UINT32_MAX); }
  bool ok() const { return ok_; }
private:
  uint32_t read(const char* key, uint32_t max) {
    const Field f = doc_.field(key);
    if (f.present && !f.number) ok_ = false;
    return f.number && f.value >= 0 && f.value < double(max) + 1 ? uint32_t(f.value) : 0;
  }
  const Doc& doc_;
  bool ok_ = true;
};

// Classifies one public command and encodes it for the UNO. The result has
// Kind::Invalid if the command is not supported. Doc needs
//   Field field(const char* key) const;  const char* text(const char* key) const;
// `matched` tells whether the UNO is known to speak our protocol.
template<class Doc>
cd::Frame command(const Doc& doc, Tags& tags, bool matched) {
  using Kind = cd::Kind;
  cd::Frame invalid;
  if (!doc.field("N").whole(1, camera_intent_wire::Opcode)) return invalid;
  const uint8_t n = uint8_t(doc.field("N").value);
  invalid.opcode = n;
  const char* h = doc.text("H");
  if (!h) h = "t";
  const Field d1 = doc.field("D1"), d2 = doc.field("D2"), d3 = doc.field("D3"), d4 = doc.field("D4");
  const bool gyro = doc.field("G").whole(1, 1);
  Stock<Doc> stock(doc);
  switch (n) {
    // The existing cockpit absolute both-track and rocker commands are
    // replaceable latest targets; other legacy motion commands retain order.
    case 1: {
      const uint8_t a = stock.byte("D1"), b = stock.byte("D2"), c = stock.byte("D3");
      if (!stock.ok()) return invalid;
      return UNO_FRAME(Kind::DriveDiscrete, n, Motor, MOTOR, UART_OP_MOTOR, tags.id(h), a, b, c);
    }
    case 2: {
      const uint8_t a = stock.byte("D1"), b = stock.byte("D2");
      const uint32_t t = stock.duration();
      if (!stock.ok()) return invalid;
      return UNO_FRAME(Kind::DriveDiscrete, n, CarTimed, CAR_TIMED, UART_OP_CAR_TIMED,
                       tags.id(h), a, b, t);
    }
    case 3: {
      const uint8_t a = stock.byte("D1"), b = stock.byte("D2");
      if (!stock.ok()) return invalid;
      return UNO_FRAME(Kind::DriveDiscrete, n, Car, CAR, UART_OP_CAR, tags.id(h), a, b);
    }
    case 4: {
      const uint8_t a = stock.byte("D1"), b = stock.byte("D2");
      if (!stock.ok()) return invalid;
      return UNO_FRAME(Kind::DriveDiscrete, n, Wheels, WHEELS, UART_OP_WHEELS, tags.id(h), a, b);
    }
    case 5: {
      if (!d1.whole(1, 3) || !d2.whole(INT16_MIN, INT16_MAX)) return invalid;
      const Kind kind = d1.value == 1 ? Kind::Pan : d1.value == 2 ? Kind::Tilt : Kind::Both;
      return UNO_FRAME(kind, n, Servo, SERVO, UART_OP_SERVO, tags.id(h),
                       uint8_t(d1.value), int16_t(d2.value));
    }
    case 7: {
      const uint8_t a = stock.byte("D1"), r = stock.byte("D2"), g = stock.byte("D3"), b = stock.byte("D4");
      const uint32_t t = stock.duration();
      if (!stock.ok()) return invalid;
      return UNO_FRAME(Kind::Light, n, LightTimed, LIGHT_TIMED, UART_OP_LIGHT_TIMED,
                       tags.id(h), a, r, g, b, t);
    }
    case 8: {
      const uint8_t a = stock.byte("D1"), r = stock.byte("D2"), g = stock.byte("D3"), b = stock.byte("D4");
      if (!stock.ok()) return invalid;
      return UNO_FRAME(Kind::Light, n, Light, LIGHT, UART_OP_LIGHT, tags.id(h), a, r, g, b);
    }
    case 21:
      if (!d1.whole(1, 2)) return invalid;
      return UNO_FRAME(Kind::Query, n, Query, QUERY, UART_OP_RANGE, tags.id(h), uint8_t(d1.value));
    case 22:
      if (!d1.whole(0, 2)) return invalid;
      return UNO_FRAME(Kind::Query, n, Query, QUERY, UART_OP_LINE, tags.id(h), uint8_t(d1.value));
    case 23:
      return UNO_FRAME(Kind::Query, n, Tagged, TAGGED, UART_OP_GROUND, tags.id(h));
    case 100:
      return stopFrame(n);
    case 101:
      if (!d1.whole(1, 3)) return invalid;
      return UNO_FRAME(Kind::DriveDiscrete, n, Select, SELECT, UART_OP_MODE, uint8_t(d1.value));
    case 102:
      if (!d1.whole(1, 9)) return invalid;
      if (d1.value == 9) return stopFrame(n);
      return UNO_FRAME(Kind::DriveLatest, n, Select, SELECT, UART_OP_ROCKER, uint8_t(d1.value));
    case 105:
      return UNO_FRAME(Kind::Light, n, Select, SELECT, UART_OP_BRIGHTNESS,
                       uint8_t(d1.whole(1, 2) ? d1.value : 0));
    case 106:
      if (!d1.whole(1, 5)) return invalid;
      return UNO_FRAME(Kind::CameraRelative, n, Select, SELECT, UART_OP_NUDGE, uint8_t(d1.value));
    case 110:
      // Explicit clear/programming also cancels old targets and has a tagged
      // reply. Only the text STOP is certain to be understood by a UNO that
      // has not identified itself.
      if (!matched) return stopFrame(n);
      return UNO_FRAME(Kind::Stop, n, Tagged, TAGGED, UART_OP_CLEAR, tags.id(h));
    case 120:
      if (!d1.whole(0, 255) || !d2.whole(0, 2) || !d3.whole(0, 255) || !d4.whole(0, 2)) return invalid;
      // Legacy neutral remains global STOP; the two manual streams have
      // separate canonical domain-only neutral frames.
      if ((!d1.value || !d2.value) && (!d3.value || !d4.value)) return stopFrame(n);
      {
        const uint8_t id = tags.numbered(h);
        cd::Frame f = UNO_FRAME(Kind::DriveLatest, n, Tank, TANK, UART_OP_TANK, id,
                                uint8_t(d1.value), uint8_t(d3.value), uint8_t(d2.value), uint8_t(d4.value), gyro);
        f.confirm = id;
        return f;
      }
    case 121:
      return UNO_FRAME(Kind::Keepalive, n, Plain, PLAIN, UART_OP_KEEPALIVE);
    case manual_motion_wire::Opcode: {
      constexpr int Scale = manual_motion_wire::Scale;
      const bool valid = d1.whole(-Scale, Scale) && d2.whole(-Scale, Scale);
      switch (manual_motion_wire::classify(valid, valid ? int32_t(d1.value) : 0, valid ? int32_t(d2.value) : 0)) {
        case manual_motion_wire::Kind::Invalid: return invalid;
        case manual_motion_wire::Kind::Neutral: return driveNeutralFrame();
        case manual_motion_wire::Kind::Drive: break;
      }
      const uint8_t id = tags.numbered(h);
      cd::Frame f = UNO_FRAME(Kind::DriveLatest, n, Arcade, ARCADE, UART_OP_ARCADE, id,
                              int16_t(d1.value), int16_t(d2.value), gyro);
      f.confirm = id;
      return f;
    }
    case camera_intent_wire::Opcode: {
      const bool valid = d1.whole(-1, 1) && d2.whole(-1, 1);
      switch (camera_intent_wire::classify(valid, valid ? int32_t(d1.value) : 0, valid ? int32_t(d2.value) : 0)) {
        case camera_intent_wire::Kind::Invalid: return invalid;
        case camera_intent_wire::Kind::Neutral: return cameraNeutralFrame();
        case camera_intent_wire::Kind::Direction: break;
      }
      return UNO_FRAME(Kind::CameraLatest, n, Camera, CAMERA, UART_OP_CAMERA,
                       int8_t(d1.value), int8_t(d2.value));
    }
    default:
      return invalid;
  }
}

// Call for each frame handed to the UART. A timed command that was refused or
// cancelled before this point must not take the place of the running one.
inline void sent(const cd::Frame& f, Tags& tags) {
  if (f.opcode != 2 && f.opcode != 7) return;
  uart_frame::Collector frame;
  for (uint8_t i = 0; i < f.len; ++i)
    if (frame.feed(uint8_t(f.bytes[i])))
      tags.hold(f.opcode == 2 ? Tags::Hold::Drive : Tags::Hold::Light, frame.body()[1]);
}

// What the ESP32 knows about the firmware on the UNO.
enum class Peer : uint8_t { Unknown, Matched, OldFirmware, OtherVersion, NoReply };
inline const char* name(Peer p) {
  switch (p) {
    case Peer::Unknown: return "unknown";
    case Peer::Matched: return "matched";
    case Peer::OldFirmware: return "old_firmware";
    case Peer::OtherVersion: return "other_version";
    case Peer::NoReply: return "no_reply";
  }
  return "unknown";
}

// Receive side and firmware check. A UNO that is silent for a second is asked
// for its protocol. One that does not answer is also asked an old JSON
// question, which only the former firmware answers; it moves nothing.
class Link {
public:
  static constexpr uint32_t ProbeMs = 1000, SilentMs = 5000;

  // Feeds one received byte. Returns the length of a public text reply
  // written to `text`, else 0.
  size_t feed(uint8_t c, uint32_t now, const Tags& tags, char* text, size_t size) {
    oldFirmwareReply(c, now);
    const uint8_t length = collector_.feed(c);
    if (!length) return 0;
    const uint8_t* body = collector_.body();
    const bool ours = (body[0] & 7) == UARTPROTOCOL_VERSION;
    heard(ours ? Peer::Matched : Peer::OtherVersion, now);
    if (ours && body[0] >> 3 == UART_OP_OK && length == BYTES_LENGTH_UART_TAGGED) confirmed_ = body[1];
    return ours ? reply(collector_.body(), length, tags, text, size) : 0;
  }
  // Id of the last OK reply, once; 0 if there is none.
  uint8_t takeConfirmed() { const uint8_t id = confirmed_; confirmed_ = 0; return id; }
  Peer peer() const { return peer_; }
  // Known to understand nothing but STOP. Silence alone is not proof: with a
  // broken UNO-to-ESP32 wire the commands still arrive.
  bool incompatible() const { return peer_ == Peer::OldFirmware || peer_ == Peer::OtherVersion; }

  // Next question for the UNO, or false if none is due.
  bool probe(uint32_t now, cd::Frame& out) {
    if (!started_) { started_ = true; heardAt_ = probedAt_ = now; }
    if (uint32_t(now - heardAt_) >= SilentMs) {
      peer_ = Peer::NoReply;
      heardAt_ = now - SilentMs; // stay silent across the clock wrap
    }
    if (uint32_t(now - heardAt_) < ProbeMs || uint32_t(now - probedAt_) < ProbeMs) return false;
    if (peer_ == Peer::Matched || !(asked_ & 1)) {
      out = UNO_FRAME(cd::Kind::Query, 0, Plain, PLAIN, UART_OP_HELLO);
    } else {
      static constexpr char question[] = "{\"H\":\"fw\",\"N\":23}"; // with a delimiter
      out.assign(cd::Kind::Query, 0, question, sizeof(question));
    }
    return true;
  }
  void probed(uint32_t now) { probedAt_ = now; ++asked_; }

private:
  void heard(Peer peer, uint32_t now) { started_ = true; peer_ = peer; heardAt_ = now; }

  // The former firmware answers the text STOP with {ok} and the question
  // above with {fw_true} or {fw_false}. Ours never sends these as text.
  void oldFirmwareReply(uint8_t c, uint32_t now) {
    if (c == '{') old_[0] = '{', oldUsed_ = 1;
    else if (oldUsed_ && oldUsed_ < sizeof(old_) - 1) {
      old_[oldUsed_++] = char(c);
      if (c != '}') return;
      old_[oldUsed_] = 0;
      oldUsed_ = 0;
      if (!strcmp(old_, "{ok}") || !strcmp(old_, "{fw_true}") || !strcmp(old_, "{fw_false}"))
        heard(Peer::OldFirmware, now);
    } else oldUsed_ = 0;
  }

  static size_t reply(uint8_t* body, uint8_t length, const Tags& tags, char* text, size_t size) {
    const uint8_t op = body[0] >> 3;
    int n = 0;
    if (op == UART_OP_DONE && length == BYTES_LENGTH_UART_PLAIN) {
      n = snprintf(text, size, "{ok}");
    } else if (op == UART_OP_VALUE && length == BYTES_LENGTH_UART_VALUE) {
      UartValue m;
      DecodeUartValue(&m, body);
      if (const char* tag = tags.text(m.id)) n = snprintf(text, size, "{%s_%u}", tag, unsigned(m.value));
    } else if (length == BYTES_LENGTH_UART_TAGGED) {
      const char* result = op == UART_OP_OK ? "ok" : op == UART_OP_TRUE ? "true" :
                           op == UART_OP_FALSE ? "false" : nullptr;
      UartTagged m;
      DecodeUartTagged(&m, body);
      const char* tag = tags.text(m.id);
      if (result && tag) n = snprintf(text, size, "{%s_%s}", tag, result);
    }
    return n > 0 && size_t(n) < size ? size_t(n) : 0;
  }

  uart_frame::Collector collector_;
  char old_[12] = {};
  uint8_t oldUsed_ = 0, asked_ = 0, confirmed_ = 0;
  bool started_ = false;
  Peer peer_ = Peer::Unknown;
  uint32_t heardAt_ = 0, probedAt_ = 0;
};
}
