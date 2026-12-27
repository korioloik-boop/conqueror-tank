#pragma once
#include "command_dispatch.h"

void serial_mux_init();
void serial_mux_pump();
bool serial_mux_client_opened(int source,uint32_t generation);
command_dispatch::Result serial_mux_client_input(const char *blob, int source);
void serial_mux_client_closed(int source);
command_dispatch::Metrics serial_mux_dispatch_metrics();
bool serial_mux_dispatch_notice(command_dispatch::Notice& out);
