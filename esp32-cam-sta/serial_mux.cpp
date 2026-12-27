#include <Arduino.h>
#include "config.h"
#include "serial_mux.h"
#include "network_transport.h"
#include "pilot_lease.h"
#include "cJSON.h"

static String rx_uno;
static uint32_t rx_generation=0;
static SemaphoreHandle_t tx_mux;
static PilotLease pilot;
static bool stopPending = true;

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
  if (n == 100) { revoke_locked(); ok = true; } // emergency stop from the admitted controller
  else if (n == 121) {
    if (!stopPending && pilot.refresh(source, now, DEADMAN_MS)) ok = uno_write_locked(blob);
  } else if (motion && stopped) {
    if (pilot.owner == source) { revoke_locked(); ok = true; }
  } else if (motion) {
    if (!stopPending && (pilot.owner == PilotLease::none || pilot.owner == source) &&
        uno_write_locked(blob)) { pilot.acquire(source, now); ok = true; }
  } else {
    // Only the admitted transport reaches this function. Preserve the existing
    // independent pilot lease for motion and actuator/sensor commands.
    if (!stopPending && ((n >= 21 && n <= 23) ||
        pilot.owner == PilotLease::none || pilot.owner == source)) ok = uno_write_locked(blob);
  }
  xSemaphoreGive(tx_mux);
  return ok;
}
void serial_mux_client_closed(int source) {
  // Closure must finish revocation before the session gate admits another
  // source. This mutex covers only bounded, nonblocking serial writes/state.
  if (xSemaphoreTake(tx_mux, portMAX_DELAY) != pdTRUE) return;
  if (pilot.owner == source) revoke_locked();
  xSemaphoreGive(tx_mux);
}
void serial_mux_init() {
  tx_mux = xSemaphoreCreateMutex();
  if (!tx_mux) { ESP.restart(); return; }
  Serial2.begin(UNO_BAUD, SERIAL_8N1, UNO_RX_PIN, UNO_TX_PIN);
  rx_uno.reserve(200);
}

void serial_mux_pump() {
  // UART framing and control intake never perform a socket write. The bounded
  // network worker owns delivery, with no per-reply Serial USB logging.
  for (int i=0; i<128 && Serial2.available(); ++i) {
    char ch = Serial2.read();
    if (ch == '{') {rx_uno = "{";rx_generation=network_transport::generation();}
    else if (rx_uno.length() && rx_uno.length() < 200) rx_uno += ch;
    if (ch == '}' && rx_uno.length() > 1) {
      network_transport::publishFor(rx_generation,rx_uno.c_str(),rx_uno.length());
      rx_uno = "";
    }
  }

  if (xSemaphoreTake(tx_mux, 0) == pdTRUE) {
    if (pilot.expired(millis(), DEADMAN_MS)) revoke_locked();
    if (stopPending) stopPending = !uno_write_locked("{\"N\":100}");
    xSemaphoreGive(tx_mux);
  }
}
