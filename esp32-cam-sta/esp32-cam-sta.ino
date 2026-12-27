#include <Arduino.h>
#include "esp_task_wdt.h"
#include "config.h"
#include "net.h"
#include "camera.h"
#include "video_diag.h"
#include "httpd_servers.h"
#include "serial_mux.h"
#include "network_transport.h"

void setup() {
  Serial.begin(115200);
  pinMode(STATUS_LED_PIN, OUTPUT);
  // net_init() must precede serial_mux_init(): it brings up the LWIP TCP/IP stack and the AP
  // netif (192.168.4.1). The network worker opens the legacy TCP server, which
  // calls into that stack, so it has to come after the network is up or it
  // locks a not-yet-created tcpip mutex and panics.
  // Subscribe before net_init so the first STA association is observed.
  video_diag::init();
  if (!net_init()) {
    // Fail closed; do not start listeners without a valid private hotspot.
    for (;;) delay(1000);
  }
  serial_mux_init();
  camera_runtime_init();
  servers_init();
  network_transport::start();

  // Task watchdog on the loop task: a hard freeze that stops loop() for
  // WDT_TIMEOUT_MS panic-reboots the chip instead of leaving it wedged until a
  // manual reset. The core may already have initialized the TWDT, so reconfigure
  // if so. idle_core_mask 0 = watch only the tasks we subscribe (the loop).
  esp_task_wdt_config_t wdt = { WDT_TIMEOUT_MS, 0, true };
  if (esp_task_wdt_init(&wdt) == ESP_ERR_INVALID_STATE) esp_task_wdt_reconfigure(&wdt);
  esp_task_wdt_add(NULL);
}

void loop() {
  serial_mux_pump();
  net_pump();
  servers_watchdog();   // reboot if the network stack wedges while connected
  esp_task_wdt_reset(); // feed the loop watchdog
  video_diag::periodic();
  delay(2);
}
