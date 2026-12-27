#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Versioned fixed-size record. One NVS blob/commit, no pointers or padding.
namespace wifi_setup {
struct Settings {
  uint8_t version;
  char sta[33], key[64], ap[33], apkey[64];
};
static_assert(sizeof(Settings) == 195, "NVS record ABI");
enum class Edit { station, hotspot, ap_only, reset };
enum class State { ap_only, connecting, connected, failed };
constexpr uint32_t ASSOC_MS = 20000;

inline bool token_ready(const char *token) {
  const size_t n = strlen(token);
  return n >= 16 && n <= 63;
}
inline bool text_ok(const char *s, size_t cap, size_t lo) {
  const char *end = static_cast<const char *>(memchr(s, 0, cap));
  if (!end || size_t(end - s) < lo) return false;
  for (; s != end; ++s) {
    if (uint8_t(*s) < 0x20 || uint8_t(*s) == 0x7f) return false;
  }
  return true;
}
inline bool valid(const Settings &v) {
  return v.version == 1 && text_ok(v.sta, sizeof(v.sta), 0) &&
    text_ok(v.key, sizeof(v.key), 0) && (!v.key[0] || (v.sta[0] && strlen(v.key) >= 8)) &&
    text_ok(v.ap, sizeof(v.ap), 1) && text_ok(v.apkey, sizeof(v.apkey), 8);
}
inline bool put(char *dst, size_t cap, const char *src) {
  size_t n = strlen(src);
  if (n >= cap) return false;
  memset(dst, 0, cap);
  memcpy(dst, src, n);
  return true;
}
inline bool edit(Settings &v, Edit op, const char *name, const char *key) {
  Settings c = v;
  if (op == Edit::ap_only) {
    memset(c.sta, 0, sizeof(c.sta));
    memset(c.key, 0, sizeof(c.key));
  } else if (op == Edit::station || op == Edit::hotspot) {
    if (!name || !*name || !key) return false;
    bool ap = op == Edit::hotspot;
    if (!put(ap ? c.ap : c.sta, 33, name) || !put(ap ? c.apkey : c.key, 64, key)) return false;
  } else return false;
  if (!valid(c)) return false;
  v = c;
  return true;
}
// A partial, corrupt, or older record must never replace working defaults.
template<typename Store>
bool load(Store &store, Settings &dest) {
  Settings temp{};
  if (store.size() != sizeof(temp) || !store.read(temp) || !valid(temp)) return false;
  dest = temp;
  return true;
}
template<typename Store>
bool commit(Store &store, const Settings &candidate, Settings &dest) {
  if (!valid(candidate) || !store.write(candidate)) return false;
  dest = candidate;
  return true;
}
inline State observe(bool enabled, bool connected, uint32_t start, uint32_t now) {
  if (!enabled) return State::ap_only;
  if (connected) return State::connected;
  return now - start < ASSOC_MS ? State::connecting : State::failed;
}
inline const char *label(State s) {
  switch(s) {
    case State::ap_only: return "ap-only";
    case State::connecting: return "connecting";
    case State::connected: return "connected";
    default: return "failed";
  }
}
// Runtime BOOT recovery requires observing a release first; keeping BOOT held
// at reset enters the Espressif ROM loader, not this application.
struct RecoveryButton {
  bool armed = false, down = false;
  uint32_t since = 0;
  bool update(bool pressed, uint32_t now) {
    if (!pressed) { armed = true; down = false; return false; }
    if (!armed) return false;
    if (!down) { down = true; since = now; }
    if (now - since < 5000) return false;
    armed = false;
    return true;
  }
};
}
