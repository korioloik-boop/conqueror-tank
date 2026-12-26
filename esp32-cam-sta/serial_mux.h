#pragma once
void serial_mux_init();
void serial_mux_pump();
bool serial_mux_client_input(const char *blob, int source);
void serial_mux_client_closed(int source);
