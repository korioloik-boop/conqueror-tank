#pragma once
#include "wifi_settings.h"
bool net_init();
void net_pump();
bool sta_connected();

struct SetupStatus {
  wifi_setup::State state;
  bool pending, scanning, scan_failed, storage_error;
  uint8_t count;
  char names[12][33];  // only names observed by an explicit nearby-network scan
};
enum class SetupResult { ok, invalid, busy, storage_error };
// HTTP task calls these; Arduino loop owns all Wi-Fi API reconfiguration.
SetupResult net_submit(wifi_setup::Edit edit, const char *name, const char *key);
bool net_request_scan();
void net_get_status(SetupStatus &out);
