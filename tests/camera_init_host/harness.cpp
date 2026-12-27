#include <cassert>
#include "Arduino.h"
#include "camera.h"

SerialOutput Serial;
static sensor_t sensor{};
static camera_config_t config{};
static bool psram, has_sensor, init_ok, mirror_ok;
static int reset_hmirror, reset_vflip, calls_mirror, calls_flip, calls_deinit;
static int requested, brightness, saturation, calls_size;
static unsigned pid;

bool psramFound() { return psram; }
esp_err_t esp_camera_deinit() { ++calls_deinit; return ESP_OK; }
sensor_t* esp_camera_sensor_get() { return has_sensor ? &sensor : nullptr; }
esp_err_t esp_camera_init(const camera_config_t* c) {
    if (!init_ok) return -1;
    config = *c;
    // The real SDK resets the sensor and refreshes its status on init.
    sensor.id.PID = pid;
    sensor.status.hmirror = reset_hmirror;
    sensor.status.vflip = reset_vflip;
    return ESP_OK;
}
static int hmirror(sensor_t* s, int value) {
    ++calls_mirror;
    requested = value;
    if (!mirror_ok) return -1;
    s->status.hmirror = value;
    return 0;
}
static int vflip(sensor_t* s, int value) {
    ++calls_flip;
    s->status.vflip = value;
    return 0;
}
static int set_brightness(sensor_t*, int v) { brightness = v; return 0; }
static int set_saturation(sensor_t*, int v) { saturation = v; return 0; }
static int set_framesize(sensor_t*, framesize_t v) {
    ++calls_size;
    assert(v == config.frame_size);
    return 0;
}
static void reset(unsigned sensor_pid, int h, int v, bool ram) {
    pid = sensor_pid; reset_hmirror = h; reset_vflip = v; psram = ram;
    init_ok = has_sensor = mirror_ok = true;
    requested = -1; brightness = saturation = 99;
    calls_mirror = calls_flip = calls_deinit = calls_size = Serial.messages = 0;
    sensor = {};
    sensor.set_hmirror = hmirror;
    sensor.set_vflip = vflip;
    sensor.set_brightness = set_brightness;
    sensor.set_saturation = set_saturation;
    sensor.set_framesize = set_framesize;
}
static void verify(unsigned id, int h, int v, bool ram) {
    reset(id, h, v, ram);
    // Fresh init after a possible /control override must use the same
    // corrected startup orientation each time, not toggle back and forth.
    for (int attempt = 1; attempt <= 2; ++attempt) {
        assert(camera_init());
#if defined(CONFIG_IDF_TARGET_ESP32S3)
        assert(calls_mirror == attempt && requested == !h);
        assert(sensor.status.hmirror == !h);
#else
        assert(calls_mirror == 0 && sensor.status.hmirror == h);
#endif
        assert(sensor.status.vflip == (id == OV3660_PID ? 1 : v));
        assert(calls_flip == (id == OV3660_PID ? attempt : 0));
        assert(brightness == (id == OV3660_PID ? 1 : 99));
        assert(saturation == (id == OV3660_PID ? -2 : 99));
        assert(calls_size == attempt && calls_deinit == 0);
        assert(config.pixel_format == PIXFORMAT_JPEG && config.jpeg_quality == 14);
        assert(config.xclk_freq_hz == 20000000);
        assert(config.frame_size == (ram ? FRAMESIZE_VGA : FRAMESIZE_QVGA));
        assert(config.fb_count == (ram ? 2 : 1));
        assert(config.fb_location == (ram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM));
        assert(config.grab_mode == (ram ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY));
        // Simulate an existing runtime override before the next SDK init.
        sensor.status.hmirror = !sensor.status.hmirror;
        sensor.status.vflip = !sensor.status.vflip;
    }
}
int main() {
    verify(OV3660_PID, 0, 0, true);
    verify(OV3660_PID, 1, 1, false);
    verify(OV2640_PID, 0, 1, true);
    verify(OV2640_PID, 1, 0, false);
    reset(OV3660_PID, 0, 0, true);
    mirror_ok = false;
    assert(camera_init());  // bad mirror write must not disable live video
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    assert(calls_mirror == 1 && Serial.messages == 1);
#else
    assert(calls_mirror == 0 && Serial.messages == 0);
#endif
    assert(calls_deinit == 0 && sensor.status.vflip == 1);
    reset(OV2640_PID, 0, 0, true);
    sensor.set_hmirror = nullptr;
    assert(camera_init());
    assert(calls_mirror == 0 && calls_deinit == 0);
    reset(OV3660_PID, 0, 0, true);
    has_sensor = false;
    assert(!camera_init() && calls_deinit == 1 && calls_mirror == 0);
    reset(OV3660_PID, 0, 0, true);
    init_ok = false;
    assert(!camera_init() && calls_deinit == 0 && calls_mirror == 0);
}
