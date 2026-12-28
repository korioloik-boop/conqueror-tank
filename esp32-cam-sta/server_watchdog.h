#pragma once

#include <mutex>
#include <stdint.h>

// State shared by loop(), stream httpd and the control httpd tasks. All events,
// including reading the injected clock, linearize inside the SAME short lock.
// Never call the camera, networking, logging or restart functions under it.
namespace server_watchdog {
enum class Reason : uint8_t { none, capture_timeout, send_timeout, camera_errors, net_timeout, server_start };
inline const char* name(Reason r) {
  switch (r) {
    case Reason::capture_timeout: return "capture_timeout";
    case Reason::send_timeout:    return "send_timeout";
    case Reason::camera_errors:   return "camera_errors";
    case Reason::net_timeout:     return "net_timeout";
    case Reason::server_start:    return "server_start";
    default:                      return "none";
  }
}

// A reset marker in RTC no-init memory (no flash writes). Only trust a marker
// after a software restart; clear it at startup. Other reset causes are not
// attributed to the application watchdog.
inline uint32_t encode(Reason r) { return 0x57444700u | uint32_t(r); }
inline Reason decode(uint32_t marker, bool software_reset) {
  if (!software_reset || marker <= encode(Reason::none) || marker > encode(Reason::server_start))
    return Reason::none;
  return static_cast<Reason>(marker & 0xff);
}

struct Health {
  bool stream_active;
  uint32_t capture_age_ms, send_age_ms, capture_errors;
  unsigned clients;
  uint32_t control_age_ms;
};

template<class Clock, class Mutex>
class State {
public:
  static constexpr unsigned Slots = 4;
  using Token = uint32_t;
  State(Clock& clock, Mutex& mutex) : clock_(clock), mutex_(mutex) {
    for (auto& fd : fds_) fd = -1;
  }
  Token beginStream() {
    Guard lock(mutex_);
    if (++generation_ == 0) ++generation_; // zero is never a live token
    phase_ = capture;
    phase_at_ = capture_at_ = send_at_ = clock_();
    return generation_;
  }
  void endStream(Token id) {
    Guard lock(mutex_);
    if (live(id)) phase_ = stopped;
  }
  void captured(Token id) {
    Guard lock(mutex_);
    if (!live(id) || phase_ != capture) return;
    errors_ = nulls_ = 0;
    phase_ = send;
    phase_at_ = capture_at_ = clock_();
  }
  void sent(Token id) {
    Guard lock(mutex_);
    if (!live(id) || phase_ != send) return;
    phase_ = capture;
    phase_at_ = send_at_ = net_at_ = clock_();
  }
  void captureProblem(Token id, bool duplicate) {
    Guard lock(mutex_);
    if (!live(id) || phase_ != capture) return;
    problem(duplicate);
  }
  void snapshotResult(bool ok) {
    Guard lock(mutex_);
    if (ok) { errors_ = nulls_ = 0; }
    else problem(false);
    // Taking a still is not stream capture or delivery progress.
  }
  void served() {
    Guard lock(mutex_); net_at_ = clock_();
  }
  void opened(int fd) {
    Guard lock(mutex_);
    if (fd < 0) return;
    for (int existing : fds_) if (existing == fd) return;
    for (auto& slot : fds_) {
      if (slot != -1) continue;
      slot = fd;
      control_at_ = net_at_ = clock_(); // publish connection and start time together
      break;
    }
  }
  void received(int fd) {
    Guard lock(mutex_);
    for (int existing : fds_) {
      if (existing == fd && fd >= 0) { control_at_ = net_at_ = clock_(); break; }
    }
  }
  void closed(int fd) {
    Guard lock(mutex_);
    for (auto& slot : fds_) if (slot == fd) slot = -1;
  }
  void copyClients(int (&out)[Slots]) {
    Guard lock(mutex_);
    for (unsigned i = 0; i < Slots; ++i) out[i] = fds_[i];
  }
  Health health() {
    Guard lock(mutex_);
    const uint32_t now = clock_();
    const unsigned n = clients();
    return {phase_ != stopped, now - capture_at_, now - send_at_, errors_,
            n, n ? now - control_at_ : 0u};
  }
  Reason poll(uint32_t frame_limit, uint32_t net_limit) {
    Guard lock(mutex_);
    // This is the decision/commit point, not timestamps saved for a later
    // decision outside the lock. Progress already published cannot be missed.
    if (tripped_ != Reason::none) return tripped_;
    const uint32_t now = clock_();
    // Unsigned elapsed time across millis() wrap; active deadlines are polled
    // much more often than one full 32-bit cycle. Zero is a valid timestamp.
    if (nulls_ >= 3) tripped_ = Reason::camera_errors;
    else if (phase_ != stopped && now - phase_at_ > frame_limit)
      tripped_ = phase_ == capture ? Reason::capture_timeout : Reason::send_timeout;
    else if (clients() && now - net_at_ > net_limit) tripped_ = Reason::net_timeout;
    return tripped_;
  }
private:
  using Guard = std::lock_guard<Mutex>;
  enum Phase { stopped, capture, send };
  bool live(Token id) const { return phase_ != stopped && generation_ == id; }
  unsigned clients() const { unsigned n = 0; for (int fd : fds_) if (fd >= 0) ++n; return n; }
  void problem(bool duplicate) {
    if (errors_ != UINT32_MAX) ++errors_;
    if (duplicate) nulls_ = 0;
    else if (nulls_ < 3) ++nulls_;
    // Repeated sensor timestamps don't advance the capture deadline; a short
    // burst of duplicate buffers is not evidence that the hardware is wedged.
  }
  Clock& clock_;
  Mutex& mutex_;
  int fds_[Slots];
  Token generation_ = 0;
  Phase phase_ = stopped;
  Reason tripped_ = Reason::none;
  uint32_t phase_at_ = 0, capture_at_ = 0, send_at_ = 0;
  uint32_t control_at_ = 0, net_at_ = 0, errors_ = 0, nulls_ = 0;
};
} // namespace server_watchdog
