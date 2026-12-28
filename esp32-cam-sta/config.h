#pragma once
// Identity and ports
#define HOSTNAME       "conqueror"
#define AP_CHANNEL     9
#define TCP_CMD_PORT   100
#define HTTP_PORT      80
#define STREAM_PORT    81
#define WS_PORT        82
#include "board_profile.h"
#define UNO_BAUD 9600
// Send {"N":100} after this much control silence
#define DEADMAN_MS     1600
#define FRAME_STALL_MS 8000
// Auto-recovery watchdogs. WDT_TIMEOUT_MS = task watchdog on the loop task,
// reboots on a hard loop/system freeze. NET_STALL_MS = network deadman: reboot
// if a WS client is connected but the device has served no stream/ws/http
// traffic for this long (a wedged WiFi/LWIP stack the loop WDT would miss).
#define WDT_TIMEOUT_MS 15000
#define NET_STALL_MS   20000
// An HTTP server that did not start is retried at this interval. If this many
// retries fail, the board restarts once, after this long without an operator.
#define SERVER_RETRY_MS 5000
#define SERVER_RETRIES_BEFORE_RESTART 6
#define SERVER_RESTART_IDLE_MS 30000
