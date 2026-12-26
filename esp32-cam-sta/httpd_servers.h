#pragma once
#include <stddef.h>
void servers_init();
void camera_runtime_init();
void ws_broadcast(const char *json, size_t len);
int  ws_client_count();
void servers_watchdog();
