#pragma once
// Copy to secrets.h, fill in real values, chmod 600 it.
// secrets.h is gitignored; never commit real values.
#define STA_SSID     "office-network-name"
#define STA_PASS     "office-network-password"
#define AP_SSID      "CONQUEROR"
#define AP_PASS      "hotspot-password"   // WPA2 needs 8+ chars
#define ACCESS_TOKEN "long-random-hex"    // openssl rand -hex 16
