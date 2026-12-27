#pragma once
// Minimal camera SDK surface used by the production camera_init().
enum framesize_t { FRAMESIZE_QVGA, FRAMESIZE_VGA };
enum { LEDC_CHANNEL_0, LEDC_TIMER_0, PIXFORMAT_JPEG, CAMERA_FB_IN_PSRAM,
       CAMERA_FB_IN_DRAM, CAMERA_GRAB_LATEST, CAMERA_GRAB_WHEN_EMPTY };
constexpr int OV3660_PID = 0x3660;
constexpr int OV2640_PID = 0x26;
using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
struct camera_config_t {
  int ledc_channel, ledc_timer;
  int pin_d0, pin_d1, pin_d2, pin_d3, pin_d4, pin_d5, pin_d6, pin_d7;
  int pin_xclk, pin_pclk, pin_vsync, pin_href, pin_sccb_sda, pin_sccb_scl;
  int pin_pwdn, pin_reset, xclk_freq_hz, pixel_format;
  framesize_t frame_size;
  int jpeg_quality, fb_count, fb_location, grab_mode;
};
struct sensor_t {
  struct { unsigned PID; } id;
  struct { unsigned char hmirror, vflip; } status;
  int (*set_hmirror)(sensor_t*, int);
  int (*set_vflip)(sensor_t*, int);
  int (*set_brightness)(sensor_t*, int);
  int (*set_saturation)(sensor_t*, int);
  int (*set_framesize)(sensor_t*, framesize_t);
};
esp_err_t esp_camera_init(const camera_config_t*);
sensor_t* esp_camera_sensor_get();
esp_err_t esp_camera_deinit();
