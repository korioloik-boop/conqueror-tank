#pragma once
#include <stddef.h>
#include <stdint.h>
void servers_init();
void camera_runtime_init();
void ws_network_pump();
int  ws_client_count();
void servers_watchdog();

// The legacy hotspot TCP command transport is mutually exclusive with the cockpit.
uint32_t operator_legacy_claim();
void operator_legacy_release(uint32_t generation);
