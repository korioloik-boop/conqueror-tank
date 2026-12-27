#pragma once
// Host I/O double for the production serializer. Not an ESP emulator.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
using esp_err_t = int;
constexpr int ESP_OK=0, ESP_FAIL=-1;
struct httpd_req_t { std::string body,type,cache; int chunks=0, fail_after=100; bool ended=false; };
inline int httpd_resp_send_chunk(httpd_req_t *r,const char *s,std::size_t n) {
  if (r->chunks++ >= r->fail_after) return ESP_FAIL;
  if (s) r->body.append(s,n); else r->ended=true;
  return ESP_OK;
}
inline void httpd_resp_set_type(httpd_req_t *r,const char *s) { r->type=s; }
inline void httpd_resp_set_hdr(httpd_req_t *r,const char *,const char *v) { r->cache=v; }
using portMUX_TYPE=int;
#define portMUX_INITIALIZER_UNLOCKED 0
inline void portENTER_CRITICAL(int*) {}
inline void portEXIT_CRITICAL(int*) {}
using arduino_event_id_t = int;
constexpr int ARDUINO_EVENT_WIFI_STA_CONNECTED=1, WL_CONNECTED=3;
struct Radio {
  void (*cb)(int)=nullptr; bool online=false;
  void onEvent(void (*handler)(int),int) { cb=handler; }
  int status() const { return online ? WL_CONNECTED : 0; }
  int RSSI() const { return -57; }
};
extern Radio WiFi;
inline int64_t esp_timer_get_time() { static int64_t t=5000000000;return ++t; }
inline uint32_t millis() { return 6000; }
struct TestSerial { template<class... T> void printf(const char*,T...) {} };
extern TestSerial Serial;
constexpr uint32_t MALLOC_CAP_INTERNAL=1, MALLOC_CAP_8BIT=2, MALLOC_CAP_SPIRAM=4;
struct multi_heap_info_t { std::size_t total_free_bytes,minimum_free_bytes,largest_free_block; };
inline void heap_caps_get_info(multi_heap_info_t *h,uint32_t caps) {
  const unsigned base=(caps & MALLOC_CAP_INTERNAL)?10000:20000;
  *h={base,base-1000,base-1200};
}
inline uint32_t heap_caps_get_free_size(uint32_t) { return 1024; }
inline uint32_t uxTaskGetStackHighWaterMark(void *) { return 2345; }
inline int esp_reset_reason() { return 7; }
