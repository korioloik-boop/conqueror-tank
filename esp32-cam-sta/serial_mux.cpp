#include <Arduino.h>
#include <WiFi.h>
#include "config.h"
#include "serial_mux.h"
#include "httpd_servers.h"
#include "pilot_lease.h"
#include "cJSON.h"

// Port 100 binds to the hotspot address only: the ELEGOO app keeps its
// zero-auth contract, and the office LAN cannot reach this socket.
static NetworkServer tcp(IPAddress(192, 168, 4, 1), TCP_CMD_PORT);
static NetworkClient cmd_client;
static String rx_uno, rx_tcp;
static SemaphoreHandle_t tx_mux;
static PilotLease pilot;
static constexpr int tcp_source = -2;
static bool stopPending = true;
// Stock heartbeat contract with the app
static unsigned long hb_sent_at = 0;
static uint8_t hb_missed = 0;
static bool hb_answered = true;

// All writes and lease decisions serialize under tx_mux; never block waiting
// for UART capacity. STOP is retried and the UNO independently expires motion.
static bool uno_write_locked(const char *s) {
  const size_t n = strlen(s);
  if (Serial2.availableForWrite() < (int)n) return false;
  return Serial2.write((const uint8_t *)s, n) == n;
}
static void revoke_locked() {
  pilot.clear();
  stopPending = !uno_write_locked("{\"N\":100}");
}
static bool number_in(cJSON *obj, const char *key, int lo, int hi) {
  auto *x = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsNumber(x) && x->valuedouble >= lo && x->valuedouble <= hi &&
         x->valuedouble == x->valueint;
}
bool serial_mux_client_input(const char *blob, int source) {
  if (!strcmp(blob, "{Heartbeat}")) return true; // connectivity only
  if (strlen(blob) > 95) return false;
  auto *doc = cJSON_ParseWithOpts(blob, nullptr, true);
  if (!doc || !cJSON_IsObject(doc) || !number_in(doc, "N", 1, 121)) {
    cJSON_Delete(doc); return false;
  }
  const int n = cJSON_GetObjectItemCaseSensitive(doc, "N")->valueint;
  const bool motion = n == 1 || n == 2 || n == 3 || n == 4 || n == 101 || n == 102 || n == 120;
  bool valid = true, stopped = false;
  if (n == 101) valid = number_in(doc, "D1", 1, 3);
  if (n == 102) {
    valid = number_in(doc, "D1", 1, 9);
    stopped = valid && cJSON_GetObjectItemCaseSensitive(doc, "D1")->valueint == 9;
  }
  if (n == 120) {
    valid = number_in(doc,"D1",0,255) && number_in(doc,"D2",0,2) &&
            number_in(doc,"D3",0,255) && number_in(doc,"D4",0,2);
    if (valid) stopped =
        (cJSON_GetObjectItemCaseSensitive(doc,"D1")->valueint == 0 || cJSON_GetObjectItemCaseSensitive(doc,"D2")->valueint == 0) &&
        (cJSON_GetObjectItemCaseSensitive(doc,"D3")->valueint == 0 || cJSON_GetObjectItemCaseSensitive(doc,"D4")->valueint == 0);
  }
  cJSON_Delete(doc);
  if (!valid || xSemaphoreTake(tx_mux, pdMS_TO_TICKS(20)) != pdTRUE) return false;
  const uint32_t now = millis();
  if (pilot.expired(now, DEADMAN_MS)) revoke_locked();
  bool ok = false;
  if (n == 100) { revoke_locked(); ok = true; } // emergency stop from any authenticated client
  else if (n == 121) {
    if (!stopPending && pilot.refresh(source, now, DEADMAN_MS)) ok = uno_write_locked(blob);
  } else if (motion && stopped) {
    if (pilot.owner == source) { revoke_locked(); ok = true; }
  } else if (motion) {
    if (!stopPending && (pilot.owner == PilotLease::none || pilot.owner == source) &&
        uno_write_locked(blob)) { pilot.acquire(source, now); ok = true; }
  } else {
    // All clients may request read-only sensor data. Commands changing modes or
    // actuator state belong to the current pilot (or an idle unit).
    if (!stopPending && ((n >= 21 && n <= 23) ||
        pilot.owner == PilotLease::none || pilot.owner == source)) ok = uno_write_locked(blob);
  }
  xSemaphoreGive(tx_mux);
  return ok;
}
void serial_mux_client_closed(int source) {
  if (xSemaphoreTake(tx_mux, pdMS_TO_TICKS(20)) != pdTRUE) return;
  if (pilot.owner == source) revoke_locked();
  xSemaphoreGive(tx_mux);
}
void serial_mux_init() {
  tx_mux = xSemaphoreCreateMutex();
  if (!tx_mux) { ESP.restart(); return; }
  Serial2.begin(UNO_BAUD, SERIAL_8N1, UNO_RX_PIN, UNO_TX_PIN);
  rx_uno.reserve(200); rx_tcp.reserve(200);
  tcp.begin();
  tcp.setNoDelay(true);
}

void serial_mux_pump() {
  // Accept one hotspot client at a time (stock behavior)
  if (!cmd_client || !cmd_client.connected()) {
    NetworkClient nc = tcp.accept();
    if (nc) {
      // The NetworkServer bind to 192.168.4.1 does not hold under dual-stack
      // lwIP (the address is wiped to the wildcard), so enforce hotspot-only
      // here: port 100 is unauthenticated, so LAN peers must be refused.
      IPAddress rip = nc.remoteIP();
      if (rip[0] != 192 || rip[1] != 168 || rip[2] != 4) {
        nc.stop();
      } else {
        if (cmd_client) { cmd_client.stop(); serial_mux_client_closed(tcp_source); }
        cmd_client = nc;
        rx_tcp = "";
        hb_missed = 0; hb_answered = true; hb_sent_at = millis();
        Serial.println("[cmd client connected]");
      }
    }
  }

  // Client bytes -> blobs (stock framing: reset on '{', strip spaces)
  for (int i=0; i<128 && cmd_client && cmd_client.connected() && cmd_client.available(); ++i) {
    char ch = cmd_client.read();
    if (ch == '{') rx_tcp = "{";
    else if (ch != ' ' && rx_tcp.length() && rx_tcp.length() < 200) rx_tcp += ch;
    if (ch == '}' && rx_tcp.length() > 1) {
      if (rx_tcp == "{Heartbeat}") {
        hb_answered = true; hb_missed = 0;
        serial_mux_client_input("{\"N\":121}", tcp_source);
      } else {
        serial_mux_client_input(rx_tcp.c_str(), tcp_source);
      }
      rx_tcp = "";
    }
  }

  // Stock heartbeat send + station-count watchdog
  if (cmd_client && cmd_client.connected()) {
    if (millis() - hb_sent_at > 1000) {
      cmd_client.print("{Heartbeat}");
      if (hb_answered) { hb_answered = false; hb_missed = 0; }
      else if (++hb_missed > 3) { cmd_client.stop(); }
      hb_sent_at = millis();
    }
    if (WiFi.softAPgetStationNum() == 0) cmd_client.stop();
  }

  // Stop the tank the moment the app client goes away (stock behavior)
  static bool was_connected = false;
  bool now_connected = cmd_client && cmd_client.connected();
  if (was_connected && !now_connected) serial_mux_client_closed(tcp_source);
  was_connected = now_connected;

  // UNO bytes -> blobs -> every controller (app, WS clients, USB log)
  for (int i=0; i<128 && Serial2.available(); ++i) {
    char ch = Serial2.read();
    if (ch == '{') rx_uno = "{";
    else if (rx_uno.length() && rx_uno.length() < 200) rx_uno += ch;
    if (ch == '}' && rx_uno.length() > 1) {
      if (now_connected) cmd_client.print(rx_uno);
      ws_broadcast(rx_uno.c_str(), rx_uno.length());
      Serial.print(rx_uno);
      rx_uno = "";
    }
  }

  if (xSemaphoreTake(tx_mux, 0) == pdTRUE) {
    if (pilot.expired(millis(), DEADMAN_MS)) revoke_locked();
    if (stopPending) stopPending = !uno_write_locked("{\"N\":100}");
    xSemaphoreGive(tx_mux);
  }
}
