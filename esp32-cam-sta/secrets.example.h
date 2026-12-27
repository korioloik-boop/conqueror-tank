#pragma once
// Copy to ignored secrets.h. Never publish that header or the resulting binary.
// Leave STA empty to start in hotspot-only mode; set the router using /wifi/.
#define STA_SSID     ""
#define STA_PASS     ""
#define AP_SSID      "CONQUEROR"
#define AP_PASS      ""  // Required: private 8-63 byte WPA2 passphrase.
#define ACCESS_TOKEN ""  // Required for setup: e.g. openssl rand -hex 16.
