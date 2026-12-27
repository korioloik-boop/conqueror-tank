#pragma once
// Explicit target selection; these are ELEGOO board revisions, not generic cameras.
#if defined(CONFIG_IDF_TARGET_ESP32S3)
# define UNO_RX_PIN 3
# define UNO_TX_PIN 40
# define STATUS_LED_PIN 46
# define PWDN_GPIO_NUM -1
# define RESET_GPIO_NUM -1
# define XCLK_GPIO_NUM 15
# define SIOD_GPIO_NUM 4
# define SIOC_GPIO_NUM 5
# define Y9_GPIO_NUM 16
# define Y8_GPIO_NUM 17
# define Y7_GPIO_NUM 18
# define Y6_GPIO_NUM 12
# define Y5_GPIO_NUM 10
# define Y4_GPIO_NUM 8
# define Y3_GPIO_NUM 9
# define Y2_GPIO_NUM 11
# define VSYNC_GPIO_NUM 6
# define HREF_GPIO_NUM 7
# define PCLK_GPIO_NUM 13
#elif defined(CONFIG_IDF_TARGET_ESP32)
// Verified against the active CAMERA_MODEL_M5STACK_WIDE in ELEGOO's original
// ESP32-WROVER-Camera.zip (2021-01-07), not the commented WROVER_KIT profile.
# define UNO_RX_PIN 33
# define UNO_TX_PIN 4
# define STATUS_LED_PIN 13
# define PWDN_GPIO_NUM -1
# define RESET_GPIO_NUM 15
# define XCLK_GPIO_NUM 27
# define SIOD_GPIO_NUM 22
# define SIOC_GPIO_NUM 23
# define Y9_GPIO_NUM 19
# define Y8_GPIO_NUM 36
# define Y7_GPIO_NUM 18
# define Y6_GPIO_NUM 39
# define Y5_GPIO_NUM 5
# define Y4_GPIO_NUM 34
# define Y3_GPIO_NUM 35
# define Y2_GPIO_NUM 32
# define VSYNC_GPIO_NUM 25
# define HREF_GPIO_NUM 26
# define PCLK_GPIO_NUM 21
#else
# error "Unsupported Conqueror board: select verified ESP32-S3 or ESP32-WROVER target."
#endif
