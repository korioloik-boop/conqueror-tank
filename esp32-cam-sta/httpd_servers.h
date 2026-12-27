#pragma once
#include <stddef.h>
#include <stdint.h>
void servers_init();
void camera_runtime_init();
void ws_broadcast(const char *json, size_t len);
bool ws_publish_dispatch(uint32_t generation,const char *json,size_t len);
int  ws_client_count();
void servers_watchdog();

// The legacy hotspot TCP command transport is mutually exclusive with the cockpit.
bool operator_legacy_claim();
void operator_legacy_release();
