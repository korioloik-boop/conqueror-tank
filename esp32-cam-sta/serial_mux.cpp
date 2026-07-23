#include <Arduino.h>
#include <WiFi.h>
#include "config.h"
#include "serial_mux.h"
#include "httpd_servers.h"

// Port 100 binds to the hotspot address only: the ELEGOO app keeps its
// zero-auth contract, and the office LAN cannot reach this socket.
static NetworkServer tcp(IPAddress(192, 168, 4, 1), TCP_CMD_PORT);
static NetworkClient cmd_client;
static String rx_uno, rx_tcp;
static SemaphoreHandle_t tx_mux;
static volatile unsigned long last_ctrl = 0;
static volatile bool had_ctrl = false;
// Stock heartbeat contract with the app
static unsigned long hb_sent_at = 0;
static uint8_t hb_missed = 0;
static bool hb_answered = true;

static void uno_write(const char *s) {
  xSemaphoreTake(tx_mux, portMAX_DELAY);
  Serial2.print(s);
  xSemaphoreGive(tx_mux);
}

void serial_mux_client_input(const char *blob) {
  last_ctrl = millis();
  if (strcmp(blob, "{Heartbeat}") == 0) return;
  had_ctrl = true;
  uno_write(blob);
}

void serial_mux_init() {
  tx_mux = xSemaphoreCreateMutex();
  Serial2.begin(UNO_BAUD, SERIAL_8N1, UNO_RX_PIN, UNO_TX_PIN);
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
        if (cmd_client) cmd_client.stop();
        cmd_client = nc;
        rx_tcp = "";
        hb_missed = 0; hb_answered = true; hb_sent_at = millis();
        Serial.println("[cmd client connected]");
      }
    }
  }

  // Client bytes -> blobs (stock framing: reset on '{', strip spaces)
  while (cmd_client && cmd_client.connected() && cmd_client.available()) {
    char ch = cmd_client.read();
    if (ch == '{') rx_tcp = "{";
    else if (ch != ' ' && rx_tcp.length() && rx_tcp.length() < 200) rx_tcp += ch;
    if (ch == '}' && rx_tcp.length() > 1) {
      if (rx_tcp == "{Heartbeat}") {
        hb_answered = true; hb_missed = 0; last_ctrl = millis();
      } else {
        serial_mux_client_input(rx_tcp.c_str());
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
  if (was_connected && !now_connected) uno_write("{\"N\":100}");
  was_connected = now_connected;

  // UNO bytes -> blobs -> every controller (app, WS clients, USB log)
  while (Serial2.available()) {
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

  // Generalized dead-man: a driver existed, then all control channels (TCP
  // client + WS clients) went quiet for DEADMAN_MS. last_ctrl is refreshed by
  // every command and heartbeat on any channel, so a purely time-based check
  // covers the TCP-gone and WS-gone cases uniformly without double-firing the
  // stock disconnect stop above.
  if (had_ctrl && millis() - last_ctrl > DEADMAN_MS) {
    uno_write("{\"N\":100}");
    had_ctrl = false;
  }
}
