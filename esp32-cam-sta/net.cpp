#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include "config.h"
#include "secrets.h"
#include "net.h"

static bool mdns_up = false;

void net_init() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);
  // Once the STA associates, the AP hops to the STA's channel.
  WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL);
  WiFi.setAutoReconnect(true);
  WiFi.begin(STA_SSID, STA_PASS);
  Serial.printf("AP %s at %s\n", AP_SSID, WiFi.softAPIP().toString().c_str());
}

bool sta_connected() { return WiFi.status() == WL_CONNECTED; }

void net_pump() {
  // LED: solid when on the LAN, 1 Hz blink while trying
  digitalWrite(STATUS_LED_PIN, sta_connected() ? HIGH : (int)((millis() / 500) % 2));

  static unsigned long last = 0;
  if (millis() - last < 2000) return;
  last = millis();
  if (sta_connected() && !mdns_up) {
    if (MDNS.begin(HOSTNAME)) {
      MDNS.addService("http", "tcp", HTTP_PORT);
      mdns_up = true;
      Serial.printf("STA %s up, mDNS %s.local\n",
                    WiFi.localIP().toString().c_str(), HOSTNAME);
    }
  }
}
