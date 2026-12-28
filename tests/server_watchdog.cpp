#include "../esp32-cam-sta/server_watchdog.h"

#include <atomic>
#include <cassert>
#include <condition_variable>
#include <thread>
#include <initializer_list>

using server_watchdog::Reason;
using server_watchdog::decode;
using server_watchdog::encode;

namespace {
thread_local bool holding_state = false;

// Pause the next caller immediately before the state lock, not after sampling
// time. This forces the previous regression's exact publication order without
// scheduling sleeps: poll begins, httpd advances, poll acquires and samples.
struct TestMutex {
  std::mutex gate, state;
  std::condition_variable cv;
  bool arm = false, waiting = false, go = false;
  void lock() {
    {
      std::unique_lock<std::mutex> l(gate);
      if (arm) {
        arm = false;
        waiting = true;
        cv.notify_all();
        cv.wait(l, [&]{ return go; });
      }
    }
    state.lock();
    assert(!holding_state); holding_state = true;
  }
  void unlock() { assert(holding_state); holding_state = false; state.unlock(); }
  void pauseNext() { std::lock_guard<std::mutex> l(gate); arm = true; waiting = go = false; }
  void paused() { std::unique_lock<std::mutex> l(gate); cv.wait(l, [&]{ return waiting; }); }
  void resume() { std::lock_guard<std::mutex> l(gate); go = true; cv.notify_all(); }
};
struct Clock {
  std::atomic<uint32_t> ms{0};
  uint32_t operator()() const { assert(holding_state); return ms.load(); }
};
struct Fixture {
  Clock clock;
  TestMutex mutex;
  server_watchdog::State<Clock, TestMutex> w{clock, mutex};
  Reason poll() { return w.poll(8000, 20000); }
};

void boundaries() {
  Fixture f;
  f.clock.ms = UINT32_MAX-4000;
  auto s = f.w.beginStream();
  f.clock.ms += 8000;
  assert(f.poll() == Reason::none);
  assert(f.w.health().capture_age_ms == 8000);
  f.w.captured(s);
  // A slow but valid capture gets a fresh send budget; waiting for a peer to
  // accept the frame is not a camera capture stall.
  f.clock.ms += 8000;
  assert(f.poll() == Reason::none);
  f.w.sent(s);
  f.clock.ms += 8001;
  f.w.snapshotResult(true); f.w.served();
  f.w.opened(10); f.w.received(10); // neither a still nor a heartbeat is video
  assert(f.poll() == Reason::capture_timeout);
  f.w.endStream(s); // a committed decision isn't reclassified later
  assert(f.poll() == Reason::capture_timeout);
}
void sendTimeout() {
  Fixture f;
  auto s = f.w.beginStream();
  f.clock.ms = 3; f.w.captured(s); f.w.opened(3);
  f.clock.ms += 8001; f.w.received(3);
  assert(f.poll() == Reason::send_timeout);
}
void networkLifecycle() {
  Fixture f;
  f.clock.ms = UINT32_MAX; f.w.opened(2); f.clock.ms = 0; f.w.received(2);
  f.w.opened(2); // same fd must not consume two slots
  f.clock.ms = 20000; assert(f.poll() == Reason::none);
  assert(f.w.health().clients == 1 && f.w.health().control_age_ms == 20000);
  f.w.served(); f.clock.ms += 1; assert(f.poll() == Reason::none);
  // Passive WS + working data path is not a wedged network, but the control
  // receive age stays visible independently of other traffic.
  assert(f.w.health().control_age_ms == 20001);
  f.w.closed(2); f.clock.ms += 99999;
  f.w.received(2); assert(f.poll() == Reason::none && !f.w.health().clients);
  f.w.opened(2); f.w.opened(5); f.w.closed(5);
  int fds[4]; f.w.copyClients(fds); assert(fds[0] == 2 && fds[1] == -1);
  assert(f.w.health().control_age_ms == 0);
  f.clock.ms += 20001; assert(f.poll() == Reason::net_timeout);

  Fixture zero;
  zero.w.opened(2); zero.clock.ms = 20001;
  assert(zero.poll() == Reason::net_timeout); // timestamp zero is armed
}
void generationsAndCaptureErrors() {
  Fixture f;
  auto old = f.w.beginStream(); f.w.endStream(old);
  f.clock.ms = 100000; assert(f.poll() == Reason::none);
  auto s = f.w.beginStream(); assert(s != old);
  f.clock.ms += 10;
  f.w.captured(old); f.w.sent(old); f.w.endStream(old);
  f.w.captureProblem(old, false);
  assert(f.w.health().stream_active && f.w.health().capture_age_ms == 10);
  for (int i = 0; i != 4; ++i) f.w.captureProblem(s, true);
  assert(f.w.health().capture_errors == 4 && f.poll() == Reason::none);
  f.w.captured(s); f.w.sent(s);
  assert(f.w.health().capture_errors == 0);
  f.clock.ms += 8001; f.w.captureProblem(s, true);
  assert(f.poll() == Reason::capture_timeout);

  Fixture g;
  g.w.snapshotResult(false); g.w.snapshotResult(false); g.w.snapshotResult(true);
  for (int i = 0; i != 3; ++i) {
    auto x = g.w.beginStream(); g.w.captureProblem(x, false); g.w.endStream(x);
    assert(g.poll() == (i == 2 ? Reason::camera_errors : Reason::none));
  }
}
void scheduledInterleaving() {
  Fixture f;
  f.clock.ms = UINT32_MAX-8;
  auto s = f.w.beginStream(); f.w.captured(s); f.w.opened(7);
  f.mutex.pauseNext();
  Reason observed = Reason::net_timeout;
  std::thread loop([&]{ observed = f.poll(); });
  f.mutex.paused();
  f.clock.ms += 16; f.w.sent(s); f.w.received(7);
  f.mutex.resume(); loop.join();
  assert(observed == Reason::none);
  auto h = f.w.health(); assert(h.send_age_ms == 0 && h.capture_age_ms == 16);
  // Disconnect/reconnect immediately before a pending health read; both the
  // stream state and the reported ages must be from the new session.
  f.mutex.pauseNext();
  std::thread http([&]{ h = f.w.health(); });
  f.mutex.paused();
  f.w.closed(7); f.w.endStream(s); f.clock.ms += 100000;
  f.w.beginStream(); f.w.opened(7);
  f.mutex.resume(); http.join();
  assert(h.stream_active && h.clients == 1 && !h.capture_age_ms && !h.send_age_ms && !h.control_age_ms);
}
}

int main() {
  boundaries(); sendTimeout(); networkLifecycle(); generationsAndCaptureErrors(); scheduledInterleaving();
  for (auto r : {Reason::capture_timeout, Reason::send_timeout, Reason::camera_errors, Reason::net_timeout, Reason::server_start}) {
    assert(decode(encode(r), true) == r && decode(encode(r), false) == Reason::none);
  }
  assert(decode(0xffffffffu, true) == Reason::none && decode(0u, true) == Reason::none);
}
