// The ESP32 dispatcher and encoder talk to the UNO receiver over a simulated
// 9600 baud line that destroys chosen frames. No motor or robot is involved.
#include "../ConquerorCar_Driver_20220311/ManualMotionIntent.h"
#include "../ConquerorCar_Driver_20220311/RemoteLease.h"
#include "../ConquerorCar_Driver_20220311/UartLink.h"
#include "../esp32-cam-sta/uno_link.h"
#include <cassert>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace cd = command_dispatch;

struct Json {
  std::map<std::string, double> numbers;
  uno_link::Field field(const char* key) const {
    uno_link::Field f;
    const auto it = numbers.find(key);
    if (it != numbers.end()) { f.present = f.number = true; f.value = it->second; }
    return f;
  }
  const char* text(const char*) const { return "t"; }
};

struct Line {
  cd::State esp{uno_link::stopFrame(), uno_link::driveNeutralFrame(), uno_link::cameraNeutralFrame()};
  uno_link::Tags tags;
  uno_link::Link link;
  UartReceiver receiver;
  RemoteLease lease;
  int16_t forward = 0, turn = 0; // what the UNO drives now
  uint32_t now = 0, freeAt = 0;
  unsigned frames = 0, drives = 0, okReplies = 0;
  std::function<bool(const cd::Frame&)> destroyed = [](const cd::Frame&) { return false; };
  bool replyLost = false;
  std::vector<std::pair<uint32_t, uint8_t>> replies;

  Line() {
    assert(esp.open(1, 1));
    run(300);
    assert(!esp.metrics().stop_pending);
  }
  cd::Status command(std::map<std::string, double> numbers) {
    return esp.submit(uno_link::command(Json{numbers}, tags, true), 1, now).status;
  }
  void drive(int f, int t) { assert(command({{"N", 122}, {"D1", double(f)}, {"D2", double(t)}}) == cd::Status::Accepted); }
  void renew() { assert(command({{"N", 121}}) == cd::Status::Accepted); }

  void uno(const cd::Frame& f) {
    for (uint8_t i = 0; i < f.len; ++i) {
      const auto event = receiver.feed(uint8_t(f.bytes[i]));
      if (event == UartReceiver::Stop) { lease.clear(); forward = turn = 0; }
      if (event != UartReceiver::Message) continue;
      if (receiver.op() == UART_OP_KEEPALIVE) lease.refresh(now);
      if (receiver.op() != UART_OP_ARCADE) continue;
      UartArcade m;
      DecodeUartArcade(&m, receiver.body());
      if (manual_motion::neutral(m.forward, m.turn)) { lease.clear(); forward = turn = 0; continue; }
      ++drives;
      lease.arm(now, RemoteLease::manual_ttl_ms);
      forward = m.forward;
      turn = m.turn;
      if (!replyLost) replies.push_back({now + 25, m.id}); // wire time both ways
    }
  }
  void answer(uint8_t id) {
    UartTagged m = {UARTPROTOCOL_VERSION, UART_OP_OK, id};
    uint8_t body[uart_frame::MaxBody] = {}, wire[uart_frame::MaxWire];
    EncodeUartTagged(&m, body);
    const uint8_t n = uart_frame::encode(body, BYTES_LENGTH_UART_TAGGED, wire);
    char text[64];
    for (uint8_t i = 0; i < n; ++i)
      if (link.feed(wire[i], now, tags, text, sizeof(text))) { assert(!strcmp(text, "{t_ok}")); ++okReplies; }
    esp.confirmed(link.takeConfirmed());
  }
  // renewing: the operator still holds the control and the network works.
  void run(uint32_t ms, bool renewing = false) {
    for (const uint32_t end = now + ms; now != end;) {
      ++now;
      if (renewing && now % 150 == 0) renew();
      if (now % 5 == 0)
        esp.tick(now, [&](const cd::Frame& f, bool urgent) {
          if (!urgent && int32_t(now - freeAt) < 0) return false;
          freeAt = now + f.len * 10000 / 9600 + 1;
          ++frames;
          if (!destroyed(f)) uno(f);
          return true;
        });
      if (!replies.empty() && replies.front().first == now) {
        answer(replies.front().second);
        replies.erase(replies.begin());
      }
      if (lease.expired(now)) { lease.clear(); forward = turn = 0; }
    }
  }
};

static std::function<bool(const cd::Frame&)> loseFirst(cd::Kind kind, unsigned count) {
  return [=](const cd::Frame& f) mutable { return f.kind == kind && count && count--; };
}

static void lost_start_and_turn_end() {
  Line l;
  l.destroyed = loseFirst(cd::Kind::DriveLatest, 1);
  l.drive(500, 0);
  l.run(150, true);
  assert(l.forward == 500);
  l.drive(500, 200);
  l.run(150, true);
  assert(l.turn == 200);
  // The dangerous case: the end of a turn is lost while W stays pressed.
  l.destroyed = loseFirst(cd::Kind::DriveLatest, 2);
  l.drive(500, 0);
  l.run(50, true);
  assert(l.turn == 200);
  l.run(250, true);
  assert(l.forward == 500 && l.turn == 0);
}
static void delivered_commands_are_not_repeated() {
  Line l;
  l.drive(500, 0);
  l.run(3000, true);
  assert(l.drives == 1 && l.okReplies == 1 && l.esp.metrics().resent <= cd::StopRepeats);
}
static void lost_reply_is_harmless() {
  Line l;
  l.replyLost = true;
  l.drive(500, 100);
  l.run(3000, true);
  assert(l.forward == 500 && l.turn == 100 && l.drives == 1 + cd::MaxResends);
  // An older OK must not confirm a newer target that was lost.
  l.drive(400, 0);
  l.run(20);
  const uint8_t old = l.tags.numbered("t") - 1;
  l.destroyed = loseFirst(cd::Kind::DriveLatest, 1);
  l.replyLost = false;
  l.drive(300, 0);
  l.run(20);
  l.answer(old);
  l.run(150);
  assert(l.forward == 300);
}
static void lost_release_and_stop() {
  for (const bool global : {false, true}) {
    Line l;
    l.drive(500, 0);
    l.run(200);
    l.destroyed = loseFirst(global ? cd::Kind::Stop : cd::Kind::DriveNeutral, 2);
    assert(l.command(global ? std::map<std::string, double>{{"N", 100}}
                            : std::map<std::string, double>{{"N", 122}, {"D1", 0}, {"D2", 0}}) == cd::Status::Accepted);
    l.run(120);
    assert(!l.forward && !l.turn);
    // The repeats never end a movement that was started after the release.
    l.destroyed = [](const cd::Frame&) { return false; };
    l.drive(500, 0);
    l.run(100);
    assert(l.command({{"N", 122}, {"D1", 0}, {"D2", 0}}) == cd::Status::Accepted);
    l.run(10);
    l.drive(-500, 0);
    l.run(300, true);
    assert(l.forward == -500);
  }
}
static uint32_t runsOn(Line& l) {
  const uint32_t from = l.now;
  while (l.forward && l.now - from < 5000) l.run(1);
  return l.now - from;
}
static void link_loss() {
  { // The network to the ESP32 is gone.
    Line l;
    l.drive(500, 0);
    l.run(1000, true);
    const uint32_t ms = runsOn(l);
    assert(ms <= cd::ManualLeaseMs + 20);
  }
  { // The ESP32 or its wire is gone: the UNO stops by itself.
    Line l;
    l.drive(500, 0);
    l.run(1000, true);
    l.destroyed = [](const cd::Frame&) { return true; };
    assert(runsOn(l) <= RemoteLease::manual_ttl_ms + 20);
  }
  { // Ordinary Wi-Fi hiccups: up to half a second without a renewal.
    Line l;
    l.drive(500, 0);
    for (const uint32_t gap : {150, 300, 500, 200, 450, 500}) {
      l.run(gap);
      l.renew();
      l.run(10);
      assert(l.forward == 500);
    }
  }
}

int main() {
  lost_start_and_turn_end();
  delivered_commands_are_not_repeated();
  lost_reply_is_harmless();
  lost_release_and_stop();
  link_loss();
  std::puts("Lost targets, releases, STOP and link interruptions passed");
}
