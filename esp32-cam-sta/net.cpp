#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <atomic>
#include "config.h"
#include "secrets.h"
#include "net.h"

using namespace wifi_setup;
namespace {
Settings defaults = {1, STA_SSID, STA_PASS, AP_SSID, AP_PASS};
struct Nvs {
  Preferences prefs;
  bool ready = false;
  size_t size() { return ready && prefs.isKey("v1") ? prefs.getBytesLength("v1") : 0; }
  bool read(Settings &s) { return ready && prefs.getBytes("v1", &s, sizeof(s)) == sizeof(s); }
  bool write(const Settings &s) { return ready && prefs.putBytes("v1", &s, sizeof(s)) == sizeof(s); }
  bool reset() { return ready && (!prefs.isKey("v1") || prefs.remove("v1")); }
} nvs;
SemaphoreHandle_t lock;
Settings desired, active;
SetupStatus status{};
bool pending = false, scan_request = false;
uint32_t queued_at = 0, attempt = 0, scan_at = 0;
bool scan_running = false, scanned = false, connected_before = false, attempt_stopped = false;
bool mdns_up = false;
uint32_t mdns_at = 0;
RecoveryButton button;
std::atomic<bool> connected_snapshot{false};

// Called on the Arduino loop only; never from an HTTPD task.
void start_sta(uint32_t now) {
  attempt = now;
  attempt_stopped = false;
  connected_before = false;
  if (mdns_up) { MDNS.end(); mdns_up = false; }
  // The core's disconnect() is a no-op while association is in progress.
  // Stop the STA interface, not the recovery hotspot, to cancel that attempt.
  WiFi.enableSTA(false);
  if (active.sta[0]) WiFi.begin(active.sta, active.key[0] ? active.key : nullptr);
}
void apply(const Settings &s, uint32_t now, bool first) {
  const bool ap = first || strcmp(active.ap, s.ap) || strcmp(active.apkey, s.apkey);
  const bool sta = first || strcmp(active.sta, s.sta) || strcmp(active.key, s.key);
  active = s;
  if (ap && !WiFi.softAP(active.ap, active.apkey, AP_CHANNEL)) {
    // Never fall back to an open network. Preserve access through the private
    // bootstrap hotspot; the authenticated owner can then replace the record.
    if (!WiFi.softAP(defaults.ap, defaults.apkey, AP_CHANNEL)) WiFi.enableAP(false);
  }
  if (sta || (!connected_snapshot.load() && active.sta[0])) start_sta(now);
}
void scan_pump(bool requested) {
  if (requested && !scan_running) {
    scan_running = WiFi.scanNetworks(true /*async*/, false /*broadcast names only*/) == WIFI_SCAN_RUNNING;
    if (!scan_running) {
      if (!active.sta[0] || attempt_stopped) WiFi.enableSTA(false);
      xSemaphoreTake(lock, portMAX_DELAY);
      status.scan_failed = true; status.scanning = false;
      xSemaphoreGive(lock);
    }
  }
  if (!scan_running) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  SetupStatus found{};
  if (n >= 0) {
    for (int i = 0; i < n && found.count < 12; ++i) {
      String name = WiFi.SSID(i);
      if (!name.length() || name.length() > 32 || name.length() != strlen(name.c_str())) continue;
      bool duplicate = false;
      for (uint8_t k = 0; k < found.count; ++k)
        if (!strcmp(name.c_str(), found.names[k])) duplicate = true;
      if (!duplicate && put(found.names[found.count], 33, name.c_str()) &&
          text_ok(found.names[found.count], 33, 1)) ++found.count;
    }
  }
  WiFi.scanDelete();
  if (!active.sta[0] || attempt_stopped) WiFi.enableSTA(false);
  scan_running = false;
  xSemaphoreTake(lock, portMAX_DELAY);
  memcpy(status.names, found.names, sizeof(status.names));
  status.count = found.count; status.scan_failed = n < 0; status.scanning = false;
  xSemaphoreGive(lock);
}
}

bool net_init() {
  // A malformed optional router default must not prevent hotspot recovery.
  if (!valid(defaults)) {
    memset(defaults.sta, 0, sizeof(defaults.sta));
    memset(defaults.key, 0, sizeof(defaults.key));
  }
  lock = xSemaphoreCreateMutex();
  if (!lock || !valid(defaults) || !token_ready(ACCESS_TOKEN) || !strcmp(defaults.apkey, "hotspot-password")) {
    // An invalid build must not start an unsecured bootstrap AP.
    Serial.println("Invalid Wi-Fi bootstrap configuration or no memory; network disabled.");
    WiFi.mode(WIFI_OFF);
    return false;
  }
  pinMode(0, INPUT_PULLUP);  // BOOT on both supported ELEGOO camera modules
  nvs.ready = nvs.prefs.begin("conqueror-wifi", false);
  desired = defaults;
  if (nvs.ready) load(nvs, desired);
  status.storage_error = !nvs.ready;
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_AP)) { Serial.println("Cannot initialize Wi-Fi"); return false; }
  WiFi.setAutoReconnect(false);
  apply(desired, millis(), true);
  status.state = active.sta[0] ? State::connecting : State::ap_only;
  return true;
}
bool sta_connected() { return connected_snapshot.load(); }

SetupResult net_submit(Edit op, const char *name, const char *key) {
  if (!lock || !xSemaphoreTake(lock, pdMS_TO_TICKS(40))) return SetupResult::busy;
  SetupResult result = SetupResult::ok;
  Settings candidate = desired;
  if (pending || status.scanning) result = SetupResult::busy;
  else if (op == Edit::reset) {
    if (nvs.reset()) desired = defaults;
    else result = SetupResult::storage_error;
  } else if (!edit(candidate, op, name, key)) result = SetupResult::invalid;
  else if (memcmp(&candidate, &desired, sizeof(candidate)) && !commit(nvs, candidate, desired))
    result = SetupResult::storage_error;
  if (result == SetupResult::ok) {
    // Give the HTTP response a chance to arrive before an AP name/key change.
    pending = status.pending = true; queued_at = millis(); status.storage_error = false;
  } else if (result == SetupResult::storage_error) status.storage_error = true;
  xSemaphoreGive(lock);
  return result;
}

bool net_request_scan() {
  if (!lock || !xSemaphoreTake(lock, pdMS_TO_TICKS(40))) return false;
  bool ok = !pending && !status.scanning && status.state != State::connecting &&
            (!scanned || millis() - scan_at >= 10000);
  if (ok) { scan_at = millis(); scanned = true; scan_request = status.scanning = true; status.scan_failed = false; }
  xSemaphoreGive(lock);
  return ok;
}
void net_get_status(SetupStatus &out) {
  if (!lock) { out = {}; out.storage_error = true; return; }
  xSemaphoreTake(lock, portMAX_DELAY); out = status; xSemaphoreGive(lock);
}

void net_pump() {
  if (!lock) return;
  uint32_t now = millis();
  if (button.update(digitalRead(0) == LOW, now)) {
    // Physical recovery takes precedence, even if a scan/update is pending.
    xSemaphoreTake(lock, portMAX_DELAY);
    if (nvs.reset()) {
      desired = defaults; status.pending = pending = true; queued_at = now - 1000;
      status.storage_error = false;
    } else status.storage_error = true;
    xSemaphoreGive(lock);
  }
  Settings next;
  bool change = false, scan = false;
  if (xSemaphoreTake(lock, 0) == pdTRUE) {
    if (pending && uint32_t(millis() - queued_at) >= 1000) { next = desired; change = true; pending = false; }
    scan = scan_request; scan_request = false;
    xSemaphoreGive(lock);
  }
  if (change) {
    apply(next, now, false);
    xSemaphoreTake(lock, portMAX_DELAY); status.pending = pending; xSemaphoreGive(lock);
  }
  static uint32_t last = 0;
  if (!scan && now - last < 100) return;
  last = now;
  scan_pump(scan);
  bool online = WiFi.status() == WL_CONNECTED && active.sta[0];
  if (!online && connected_before) start_sta(now);
  State s = observe(active.sta[0], online, attempt, now);
  if (s == State::failed && !attempt_stopped) {
    WiFi.enableSTA(false); attempt_stopped = true;
  }
  if (s == State::failed && !scan_running && now - attempt >= 90000) {
    start_sta(now); s = State::connecting;
  }
  connected_before = online;
  connected_snapshot.store(online);
  xSemaphoreTake(lock, portMAX_DELAY); status.state = s; xSemaphoreGive(lock);
  digitalWrite(STATUS_LED_PIN, online ? HIGH : (int)((now / 500) % 2));
  if (online && !mdns_up && now - mdns_at >= 2000) {
    mdns_at = now;
    if (MDNS.begin(HOSTNAME)) { MDNS.addService("http", "tcp", HTTP_PORT); mdns_up = true; }
  }
}
