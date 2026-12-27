#pragma once
#include <stddef.h>
void servers_init();
void camera_runtime_init();
void ws_broadcast(const char *json, size_t len);
int  ws_client_count();
void servers_watchdog();

// The legacy hotspot TCP command transport is mutually exclusive with the cockpit.
bool operator_legacy_claim();
void operator_legacy_release();
