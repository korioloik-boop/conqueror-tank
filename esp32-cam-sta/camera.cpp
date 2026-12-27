#include <Arduino.h>
#include "camera.h"

#include "board_profile.h"
bool camera_init() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer   = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM;  c.pin_d1 = Y3_GPIO_NUM;
  c.pin_d2 = Y4_GPIO_NUM;  c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM;  c.pin_d5 = Y7_GPIO_NUM;
  c.pin_d6 = Y8_GPIO_NUM;  c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM;   c.pin_pclk = PCLK_GPIO_NUM;
  c.pin_vsync = VSYNC_GPIO_NUM; c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM; c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM;   c.pin_reset = RESET_GPIO_NUM;
  // Clock and buffering match ELEGOO's S3 build: 20 MHz xclk, PSRAM frame
  // buffers, grab-latest (the S3-EYE has 8 MB OPI PSRAM, so this is safe).
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  // Default to VGA + quality 14 (lighter than SVGA/12) so the MJPEG stream puts
  // less sustained load on WiFi/heap, which reduces wedging. /control?var=
  // framesize|quality can still raise it live.
  c.frame_size   = psramFound() ? FRAMESIZE_VGA : FRAMESIZE_QVGA;
  c.jpeg_quality = 14;
  c.fb_count     = psramFound() ? 2 : 1;
  c.fb_location  = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  c.grab_mode    = psramFound() ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY;
  esp_err_t err = esp_camera_init(&c);
  if (err != ESP_OK) {
    Serial.printf("camera init failed 0x%x\n", err);
    return false;
  }
  sensor_t *s = esp_camera_sensor_get();
  // Match ELEGOO's stock orientation. Their firmware flips the OV3660 back
  // ("flip it back") because the module is mounted rotated; without it the feed
  // is upside down. Runtime /control?var=vflip|hmirror can still override this.
  if (!s) { esp_camera_deinit(); return false; }
  if (s->id.PID == OV3660_PID) {
    s->set_vflip(s, 1);
    s->set_brightness(s, 1);
    s->set_saturation(s, -2);
  }
  s->set_framesize(s, c.frame_size);
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  // The newer S3 module's physical image is horizontally reversed with
  // the previous defaults (#46). Reverse the sensor's freshly initialized
  // mirror state rather than assume that all sensor drivers reset to 0.
  // This changes the JPEG at its source, including snapshots, with no
  // per-frame work. Leave the established WROVER and vertical orientation
  // alone. The driver resets the sensor on each fresh esp_camera_init().
  const int hmirror = s->status.hmirror ? 0 : 1;
  if (!s->set_hmirror || s->set_hmirror(s, hmirror) != 0) {
    // Orientation failure alone must not make an otherwise working camera
    // unavailable. Report it, and retain the runtime /control override.
    Serial.printf("camera hmirror failed (pid=0x%x, requested=%d)\n",
                  (unsigned)s->id.PID, hmirror);
  } else {
    Serial.printf("camera orientation pid=0x%x hmirror=%d vflip=%d\n",
                  (unsigned)s->id.PID, hmirror, (int)s->status.vflip);
  }
#endif
  return true;
}
