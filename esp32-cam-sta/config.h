#pragma once
// Identity and ports
#define HOSTNAME       "conqueror"
#define AP_CHANNEL     9
#define TCP_CMD_PORT   100
#define HTTP_PORT      80
#define STREAM_PORT    81
#define WS_PORT        82
// Serial bridge to the UNO. ELEGOO's S3 camera uses UART2 on these pins
// (Serial2.begin(9600, SERIAL_8N1, 3, 40)); the older WROVER used 33/4.
#define UNO_RX_PIN     3
#define UNO_TX_PIN     40
#define UNO_BAUD       9600
// Status LED. GPIO13 is the camera PCLK on the S3-EYE, so use GPIO46 (the pin
// ELEGOO's S3 firmware drives for its status LED).
#define STATUS_LED_PIN 46
// Send {"N":100} after this much control silence
#define DEADMAN_MS     3000
// Auto-recovery watchdogs. WDT_TIMEOUT_MS = task watchdog on the loop task,
// reboots on a hard loop/system freeze. NET_STALL_MS = network deadman: reboot
// if a WS client is connected but the device has served no stream/ws/http
// traffic for this long (a wedged WiFi/LWIP stack the loop WDT would miss).
#define WDT_TIMEOUT_MS 15000
#define NET_STALL_MS   20000
