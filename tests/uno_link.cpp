// Host test of both ends of the UART link: JSON command -> ESP32 encoder ->
// UNO receiver, UNO reply -> public text, and the firmware check.
#include "uno_link_host.h"
#include "../ConquerorCar_Driver_20220311/UartLink.h"
#include <cassert>

using namespace uno_link;
using cd::Kind;

static Tags tags;
static cd::Frame encode(const char* json, bool matched = true) {
  return command(FlatJson{json}, tags, matched);
}
// Runs a frame through the UNO receiver, which must report exactly one event.
static UartReceiver uno;
static UartReceiver::Event receive(const cd::Frame& f) {
  auto event = UartReceiver::None;
  for (unsigned i = 0; i < f.len; ++i) {
    const auto e = uno.feed(uint8_t(f.bytes[i]));
    if (e == UartReceiver::None) continue;
    assert(event == UartReceiver::None);
    event = e;
  }
  return event;
}
template<class M>
static M sent(const char* json, Kind kind, uint8_t op, int (*decode)(M*, unsigned char*), uint8_t size) {
  const auto f = encode(json);
  assert(f.kind == kind && f.len <= uart_frame::MaxWire);
  assert(receive(f) == UartReceiver::Message && uno.op() == op && uno.length() == size);
  M m;
  decode(&m, uno.body());
  assert(m.version == UARTPROTOCOL_VERSION && m.op == op);
  return m;
}
#define SENT(json, kind, op, Name, SIZE) \
  sent<Uart##Name>(json, kind, op, DecodeUart##Name, BYTES_LENGTH_UART_##SIZE)

static void commands() {
  const auto motor = SENT("{\"H\":\"m\",\"N\":1,\"D1\":2,\"D2\":255,\"D3\":1}", Kind::DriveDiscrete, UART_OP_MOTOR, Motor, MOTOR);
  assert(motor.selection == 2 && motor.speed == 255 && motor.direction == 1 && !strcmp(tags.text(motor.id), "m"));
  const auto timed = SENT("{\"N\":2,\"D1\":3,\"D2\":100,\"T\":4294967295}", Kind::DriveDiscrete, UART_OP_CAR_TIMED, CarTimed, CAR_TIMED);
  assert(timed.direction == 3 && timed.speed == 100 && timed.duration == 4294967295u && !strcmp(tags.text(timed.id), "t"));
  const auto car = SENT("{\"N\":3,\"D1\":4,\"D2\":90}", Kind::DriveDiscrete, UART_OP_CAR, Car, CAR);
  assert(car.direction == 4 && car.speed == 90);
  const auto wheels = SENT("{\"N\":4,\"D1\":10,\"D2\":250}", Kind::DriveDiscrete, UART_OP_WHEELS, Wheels, WHEELS);
  assert(wheels.left == 10 && wheels.right == 250);
  const auto servo = SENT("{\"N\":5,\"D1\":2,\"D2\":-32768}", Kind::Tilt, UART_OP_SERVO, Servo, SERVO);
  assert(servo.axis == 2 && servo.angle == -32768);
  assert(encode("{\"N\":5,\"D1\":1,\"D2\":9}").kind == Kind::Pan && encode("{\"N\":5,\"D1\":3,\"D2\":9}").kind == Kind::Both);
  const auto flash = SENT("{\"N\":7,\"D1\":0,\"D2\":1,\"D3\":2,\"D4\":3,\"T\":70000}", Kind::Light, UART_OP_LIGHT_TIMED, LightTimed, LIGHT_TIMED);
  assert(!flash.sequence && flash.red == 1 && flash.green == 2 && flash.blue == 3 && flash.duration == 70000);
  const auto light = SENT("{\"N\":8,\"D1\":4,\"D2\":255,\"D3\":128,\"D4\":7}", Kind::Light, UART_OP_LIGHT, Light, LIGHT);
  assert(light.sequence == 4 && light.red == 255 && light.green == 128 && light.blue == 7);
  assert(SENT("{\"N\":21,\"D1\":2}", Kind::Query, UART_OP_RANGE, Query, QUERY).what == 2);
  assert(SENT("{\"N\":22,\"D1\":0}", Kind::Query, UART_OP_LINE, Query, QUERY).what == 0);
  SENT("{\"N\":23}", Kind::Query, UART_OP_GROUND, Tagged, TAGGED);
  assert(SENT("{\"N\":101,\"D1\":3}", Kind::DriveDiscrete, UART_OP_MODE, Select, SELECT).value == 3);
  assert(SENT("{\"N\":102,\"D1\":8}", Kind::DriveLatest, UART_OP_ROCKER, Select, SELECT).value == 8);
  assert(SENT("{\"N\":105,\"D1\":2}", Kind::Light, UART_OP_BRIGHTNESS, Select, SELECT).value == 2);
  assert(SENT("{\"N\":106,\"D1\":5}", Kind::CameraRelative, UART_OP_NUDGE, Select, SELECT).value == 5);
  SENT("{\"H\":\"c\",\"N\":110}", Kind::Stop, UART_OP_CLEAR, Tagged, TAGGED);
  const auto tank = SENT("{\"N\":120,\"D1\":180,\"D2\":1,\"D3\":170,\"D4\":2,\"G\":1}", Kind::DriveLatest, UART_OP_TANK, Tank, TANK);
  assert(tank.a_speed == 180 && tank.a_direction == 1 && tank.b_speed == 170 && tank.b_direction == 2 && tank.gyro);
  SENT("{\"N\":121}", Kind::Keepalive, UART_OP_KEEPALIVE, Plain, PLAIN);
  // Every value of the two manual streams survives, including the signs.
  for (int f = -1000; f <= 1000; ++f) {
    const int t = 1000 - (f < 0 ? -f : f);
    const auto json = "{\"N\":122,\"D1\":" + std::to_string(f) + ",\"D2\":" + std::to_string(-t) + "}";
    const auto m = SENT(json.c_str(), Kind::DriveLatest, UART_OP_ARCADE, Arcade, ARCADE);
    assert(m.forward == f && m.turn == -t && !m.gyro);
  }
  for (int p = -1; p <= 1; ++p) for (int t = -1; t <= 1; ++t) {
    const auto json = "{\"N\":123,\"D1\":" + std::to_string(p) + ",\"D2\":" + std::to_string(t) + "}";
    const auto m = SENT(json.c_str(), p || t ? Kind::CameraLatest : Kind::CameraNeutral, UART_OP_CAMERA, Camera, CAMERA);
    assert(m.pan == p && m.tilt == t);
  }
}
static void ranges() {
  // JSON has one number type, so 1.0 and 1e0 are as good as 1.
  assert(SENT("{\"N\":122.0,\"D1\":-1e3,\"D2\":2.0,\"G\":1}", Kind::DriveLatest, UART_OP_ARCADE, Arcade, ARCADE).gyro);
  for (const char* g : {"0", "2", "true", "\"1\"", "null"})
    assert(!SENT((std::string("{\"N\":122,\"D1\":500,\"D2\":0,\"G\":") + g + "}").c_str(), Kind::DriveLatest, UART_OP_ARCADE, Arcade, ARCADE).gyro);
  for (const char* json : {
         "{\"D1\":1}", "{\"N\":0}", "{\"N\":6}", "{\"N\":99,\"D1\":1}", "{\"N\":124}", "{\"N\":1.5}", "{\"N\":\"1\"}",
         "{\"N\":5,\"D1\":4,\"D2\":0}", "{\"N\":5,\"D1\":1}", "{\"N\":5,\"D1\":1,\"D2\":32768}", "{\"N\":5,\"D1\":1,\"D2\":0.5}",
         "{\"N\":21,\"D1\":3}", "{\"N\":21}", "{\"N\":22,\"D1\":3}", "{\"N\":101,\"D1\":4}", "{\"N\":101}",
         "{\"N\":102,\"D1\":10}", "{\"N\":106,\"D1\":6}",
         "{\"N\":120,\"D1\":256,\"D2\":1,\"D3\":1,\"D4\":1}", "{\"N\":120,\"D1\":1,\"D2\":3,\"D3\":1,\"D4\":1}", "{\"N\":120,\"D1\":1}",
         "{\"N\":122,\"D1\":1001,\"D2\":0}", "{\"N\":122,\"D1\":5}", "{\"N\":122,\"D1\":0.25,\"D2\":0}", "{\"N\":122,\"D1\":\"5\",\"D2\":0}",
         "{\"N\":123,\"D1\":2,\"D2\":0}", "{\"N\":123,\"D1\":1}", "{\"N\":3,\"D1\":\"3\",\"D2\":100}"})
    assert(encode(json).kind == Kind::Invalid);
  // Loosely checked stock fields: nothing is wrapped into another speed.
  const auto car = SENT("{\"N\":3,\"D1\":3,\"D2\":300}", Kind::DriveDiscrete, UART_OP_CAR, Car, CAR);
  assert(car.direction == 3 && car.speed == 0);
  assert(SENT("{\"N\":4,\"D1\":-1,\"D2\":12.7}", Kind::DriveDiscrete, UART_OP_WHEELS, Wheels, WHEELS).right == 12);
  assert(SENT("{\"N\":2,\"D1\":3,\"D2\":9,\"T\":4294967296}", Kind::DriveDiscrete, UART_OP_CAR_TIMED, CarTimed, CAR_TIMED).duration == 0);
}
static void stops() {
  for (const char* json : {"{\"N\":100}", "{\"H\":\"t\",\"N\":100}", "{\"N\":102,\"D1\":9}",
                           "{\"N\":120,\"D1\":0,\"D2\":1,\"D3\":9,\"D4\":0}"}) {
    const auto f = encode(json);
    assert(f.kind == Kind::Stop && !strcmp(f.bytes, "{\"N\":100}") && receive(f) == UartReceiver::Stop);
  }
  assert(encode("{\"N\":122,\"D1\":1,\"D2\":-1}").kind == Kind::DriveNeutral);
  // N110 must also stop a UNO whose firmware is not known to match.
  assert(encode("{\"N\":110}", false).kind == Kind::Stop && receive(encode("{\"N\":110}", false)) == UartReceiver::Stop);
  // STOP right after a frame that lost its end, then normal traffic.
  auto torn = encode("{\"N\":122,\"D1\":500,\"D2\":0}");
  --torn.len;
  assert(receive(torn) == UartReceiver::None && receive(stopFrame()) == UartReceiver::Stop);
  assert(receive(encode("{\"N\":121}")) == UartReceiver::Message);
  for (const char* other : {"{\"N\":10}", "{\"N\":101,\"D1\":1}", "{\"N\":1000}", "{\"N\":121}", "{\"D1\":100}"}) {
    for (const char* c = other; *c; ++c) assert(uno.feed(uint8_t(*c)) != UartReceiver::Stop);
    uno.feed(0);
  }
}
static void damage() {
  for (const char* json : {"{\"N\":122,\"D1\":500,\"D2\":0,\"G\":1}", "{\"N\":121}",
                           "{\"N\":7,\"D1\":0,\"D2\":0,\"D3\":0,\"D4\":0,\"T\":0}"}) {
    const auto good = encode(json);
    for (unsigned bit = 0; bit < good.len * 8u; ++bit) {
      auto bad = good;
      bad.bytes[bit / 8] = char(bad.bytes[bit / 8] ^ (1 << bit % 8));
      assert(receive(bad) != UartReceiver::Message);
      uno.feed(0);
      assert(receive(good) == UartReceiver::Message);
    }
    for (unsigned lost = 1; lost < good.len; ++lost) { // 0 only protects from noise
      auto bad = good;
      memmove(bad.bytes + lost, bad.bytes + lost + 1, --bad.len - lost);
      assert(receive(bad) != UartReceiver::Message);
      uno.feed(0);
    }
  }
  // Noise or a lost delimiter must not take the next message with it: the
  // release of the stick is sent once.
  uno.feed(0xff);
  assert(receive(driveNeutralFrame()) == UartReceiver::Message);
  auto open = encode("{\"N\":121}");
  --open.len;
  receive(open);
  unsigned messages = 0;
  const auto release = driveNeutralFrame();
  for (unsigned i = 0; i < release.len; ++i) messages += uno.feed(uint8_t(release.bytes[i])) == UartReceiver::Message;
  assert(messages == 2 && uno.op() == UART_OP_ARCADE);
  for (unsigned i = 0; i < 1000; ++i) assert(uno.feed(0xff) == UartReceiver::None); // bounded buffer
  uno.feed(0);
  assert(receive(encode("{\"N\":121}")) == UartReceiver::Message);
}
static void tag_table() {
  Tags t;
  const auto timed = [&](const char* tag, const char* rest) {
    return command(FlatJson{"{\"H\":\"" + std::string(tag) + "\"," + rest + "}"}, t, true);
  };
  const auto drive = t.id("long drive"), light = t.id("long light");
  sent(timed("long drive", "\"N\":2,\"D1\":3,\"D2\":9,\"T\":60000"), t);
  sent(timed("long light", "\"N\":7,\"D1\":0,\"T\":60000"), t);
  timed("refused", "\"N\":7,\"D1\":0,\"T\":60000"); // never reaches the UART
  const auto d = t.id("d");
  assert(t.id("d") == d && t.id("t") != d);
  for (int i = 0; i < 1000; ++i) {
    const auto tag = "tag" + std::to_string(i);
    assert(!strcmp(t.text(t.id(tag.c_str())), tag.c_str()));
    assert(t.id("d") == d); // recently used
  }
  assert(!strcmp(t.text(drive), "long drive") && !strcmp(t.text(light), "long light"));
  assert(!Tags().text(200) && !Tags().text(0));
}
static std::string feed(Link& link, const cd::Frame& f, uint32_t now) {
  char text[128];
  std::string out;
  for (unsigned i = 0; i < f.len; ++i)
    if (const size_t n = link.feed(uint8_t(f.bytes[i]), now, tags, text, sizeof(text))) out.append(text, n);
  return out;
}
static cd::Frame textFrame(const char* s) {
  cd::Frame f;
  f.assign(Kind::Query, 0, s, strlen(s));
  return f;
}
static void replies() {
  Link link;
  const uint8_t id = tags.id("gyro");
  const auto say = [&](uint8_t op) { return feed(link, UNO_FRAME(Kind::Query, 0, Tagged, TAGGED, op, id), 0); };
  assert(say(UART_OP_OK) == "{gyro_ok}" && say(UART_OP_TRUE) == "{gyro_true}" && say(UART_OP_FALSE) == "{gyro_false}");
  assert(feed(link, UNO_FRAME(Kind::Query, 0, Value, VALUE, UART_OP_VALUE, id, 1023), 0) == "{gyro_1023}");
  assert(feed(link, UNO_FRAME(Kind::Query, 0, Plain, PLAIN, UART_OP_DONE), 0) == "{ok}");
  assert(feed(link, UNO_FRAME(Kind::Query, 0, Plain, PLAIN, UART_OP_HELLO), 0) == "");
  assert(feed(link, UNO_FRAME(Kind::Query, 0, Tagged, TAGGED, UART_OP_OK, 250), 0) == ""); // unknown id
  assert(link.peer() == Peer::Matched);
}
static void firmware_check() {
  Link link;
  cd::Frame f;
  uint32_t now = UINT32_MAX - 2500; // across the clock wrap
  assert(!link.probe(now, f) && link.peer() == Peer::Unknown);
  bool hello = false, question = false;
  for (int i = 0; i < 60; ++i) {
    now += 100;
    if (!link.probe(now, f)) continue;
    link.probed(now);
    const auto event = receive(f);
    hello |= event == UartReceiver::Message && uno.op() == UART_OP_HELLO;
    question |= event == UartReceiver::WrongPeer && uno.peerSpeaksText();
    uno.feed(0);
  }
  assert(hello && question && link.peer() == Peer::NoReply && !link.incompatible());
  for (const char* reply : {"{ok}", "{fw_true}", "{fw_false}"}) {
    Link l;
    feed(l, textFrame(reply), now);
    assert(l.peer() == Peer::OldFirmware && l.incompatible());
  }
  cd::Frame busy;
  busy.assign(Kind::Query, 0, "{pilot_busy}", sizeof("{pilot_busy}"));
  feed(link, busy, now); // our own UNO after the JSON question
  assert(link.peer() == Peer::NoReply);
  feed(link, UNO_FRAME(Kind::Query, 0, Plain, PLAIN, UART_OP_HELLO), now);
  assert(link.peer() == Peer::Matched);
  // While replies arrive there are no extra questions.
  for (int i = 0; i < 50; ++i) {
    now += 700;
    assert(!link.probe(now, f));
    feed(link, UNO_FRAME(Kind::Query, 0, Plain, PLAIN, UART_OP_DONE), now);
  }
  uint8_t body[1] = {uint8_t(2 | UART_OP_HELLO << 3)}, wire[uart_frame::MaxWire];
  cd::Frame later;
  later.assign(Kind::Query, 0, reinterpret_cast<char*>(wire), uart_frame::encode(body, 1, wire));
  feed(link, later, now);
  assert(link.peer() == Peer::OtherVersion && link.incompatible());
  assert(receive(later) == UartReceiver::WrongPeer && !uno.peerSpeaksText());
}
static void dispatcher() {
  cd::State s(stopFrame(), driveNeutralFrame(), cameraNeutralFrame());
  cd::Frame last;
  const auto write = [&](const cd::Frame& f, bool) { last = f; return true; };
  assert(s.open(4, 1));
  s.tick(0, write);
  assert(last.kind == Kind::Stop);
  // Equal queries still coalesce, different tags do not.
  assert(s.submit(encode("{\"H\":\"d\",\"N\":21,\"D1\":2}"), 4, 1).replaced == 0);
  assert(s.submit(encode("{\"H\":\"d\",\"N\":21,\"D1\":2}"), 4, 2).replaced == 1);
  assert(s.submit(encode("{\"H\":\"e\",\"N\":21,\"D1\":2}"), 4, 3).replaced == 0);
  // With a wrong UNO firmware only stopping commands are accepted.
  const auto refused = s.submit(encode("{\"N\":122,\"D1\":500,\"D2\":0}"), 4, 4, true);
  assert(refused.status == cd::Status::UnoFirmware && !strcmp(cd::name(refused.status), "uno_firmware"));
  assert(s.submit(encode("{\"N\":121}"), 4, 5, true).status == cd::Status::UnoFirmware);
  for (const char* json : {"{\"N\":122,\"D1\":0,\"D2\":0}", "{\"N\":123,\"D1\":0,\"D2\":0}", "{\"N\":100}"})
    assert(s.submit(encode(json), 4, 6, true).accepted());
  assert(!s.metrics().intent && s.metrics().uno_firmware == 2);
}
int main() {
  commands(); ranges(); stops(); damage(); tag_table(); replies(); firmware_check(); dispatcher();
}
