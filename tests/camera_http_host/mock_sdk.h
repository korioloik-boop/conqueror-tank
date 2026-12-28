#pragma once
// Host double of the ESP-IDF surface used by httpd_servers.cpp: camera frames,
// clock and network output are controlled by harness.cpp. Not an ESP emulator.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0, ESP_FAIL = -1;

// ---- Clock and FreeRTOS ---------------------------------------------------
extern int64_t clock_us;
inline uint32_t millis() { return uint32_t(clock_us / 1000); }
void delay(uint32_t ms);
struct portMUX_TYPE { int depth; };
#define portMUX_INITIALIZER_UNLOCKED {0}
void portENTER_CRITICAL(portMUX_TYPE*);
void portEXIT_CRITICAL(portMUX_TYPE*);
struct MockMutex { bool taken = false; };
using SemaphoreHandle_t = MockMutex*;
constexpr int pdTRUE = 1, pdFALSE = 0;
inline uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
SemaphoreHandle_t xSemaphoreCreateMutex();
int xSemaphoreTake(SemaphoreHandle_t, uint32_t ticks);
void xSemaphoreGive(SemaphoreHandle_t);

// ---- Board ----------------------------------------------------------------
#define RTC_NOINIT_ATTR
#define PROGMEM
constexpr int ESP_RST_POWERON = 1, ESP_RST_SW = 3;
extern int reset_reason;
inline int esp_reset_reason() { return reset_reason; }
bool psramFound();
struct Board { int restarts = 0; void restart() { ++restarts; } unsigned getFreeHeap() { return 1000; } };
extern Board ESP;
struct SerialOutput {
  std::string last;
  void println(const char* s) { last = s; }
  template<class... T> void printf(const char*, T... values) { last.clear(); (add(values), ...); }
private:
  void add(const char* s) { last += s; }
  template<class T> void add(T) {}
};
extern SerialOutput Serial;

// ---- Camera ---------------------------------------------------------------
enum framesize_t { FRAMESIZE_QQVGA = 1, FRAMESIZE_QVGA = 5, FRAMESIZE_VGA = 8, FRAMESIZE_UXGA = 13 };
struct camera_fb_t {
  uint8_t* buf; size_t len;
  struct { int64_t tv_sec; int64_t tv_usec; } timestamp;
};
struct sensor_t {
  int (*set_framesize)(sensor_t*, framesize_t);
  int (*set_quality)(sensor_t*, int);
  int (*set_vflip)(sensor_t*, int);
  int (*set_hmirror)(sensor_t*, int);
  int (*set_brightness)(sensor_t*, int);
};
camera_fb_t* esp_camera_fb_get();
void esp_camera_fb_return(camera_fb_t*);
sensor_t* esp_camera_sensor_get();

// ---- Sockets --------------------------------------------------------------
constexpr int MOCK_AF_INET = 2, MOCK_AF_INET6 = 10;
#define AF_INET MOCK_AF_INET
#define AF_INET6 MOCK_AF_INET6
#define SHUT_RDWR 2
#define sockaddr_storage mock_sockaddr_storage
#define sockaddr_in mock_sockaddr_in
#define sockaddr_in6 mock_sockaddr_in6
#define sockaddr mock_sockaddr
#define socklen_t mock_socklen_t
// The firmware's own calls only: never touch a descriptor of the test process.
#define getpeername mock_getpeername
#define shutdown mock_shutdown
#define close mock_close
using mock_socklen_t = unsigned;
struct mock_sockaddr { int family; };
struct mock_sockaddr_storage { int ss_family; uint32_t space[8]; };
struct mock_sockaddr_in { int sin_family; struct { uint32_t s_addr; } sin_addr; };
struct mock_sockaddr_in6 { int sin6_family; struct { struct { uint32_t u32_addr[4]; } un; } sin6_addr; };
inline uint32_t lwip_htonl(uint32_t v) {
  return (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
}
int mock_getpeername(int fd, mock_sockaddr*, mock_socklen_t*);
int mock_shutdown(int fd, int how);
int mock_close(int fd);

// ---- HTTP server ----------------------------------------------------------
struct MockServer;
using httpd_handle_t = MockServer*;
constexpr int HTTP_GET = 1, HTTPD_SOCK_ERR_FAIL = -1;
constexpr int HTTPD_WS_TYPE_TEXT = 1;
struct httpd_req_t {
  int method = HTTP_GET;
  httpd_handle_t handle = nullptr;
  int fd = -1;
  std::string query;
  // Response, copied at the time of the call.
  std::string status = "200 OK", type, body;
  std::map<std::string, std::string> headers;
  int sends = 0;
};
struct httpd_uri_t {
  const char* uri; int method; esp_err_t (*handler)(httpd_req_t*); bool is_websocket;
};
struct httpd_config_t {
  bool lru_purge_enable; int recv_wait_timeout, send_wait_timeout, server_port, max_uri_handlers,
      ctrl_port, max_open_sockets; void (*close_fn)(httpd_handle_t, int);
};
inline httpd_config_t HTTPD_DEFAULT_CONFIG() { return {false, 5, 5, 80, 8, 32768, 7, nullptr}; }
struct MockServer { httpd_config_t config; std::map<std::string, httpd_uri_t> uris; };
struct httpd_ws_frame_t { bool final; int type; uint8_t* payload; size_t len; };
esp_err_t httpd_start(httpd_handle_t*, const httpd_config_t*);
esp_err_t httpd_stop(httpd_handle_t);
esp_err_t httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t*);
esp_err_t httpd_req_get_url_query_str(httpd_req_t*, char*, size_t);
esp_err_t httpd_query_key_value(const char* q, const char* key, char* out, size_t n);
int httpd_req_to_sockfd(httpd_req_t*);
void httpd_resp_set_status(httpd_req_t*, const char*);
void httpd_resp_set_type(httpd_req_t*, const char*);
void httpd_resp_set_hdr(httpd_req_t*, const char*, const char*);
esp_err_t httpd_resp_send(httpd_req_t*, const char*, size_t);
esp_err_t httpd_resp_sendstr(httpd_req_t*, const char*);
esp_err_t httpd_resp_send_chunk(httpd_req_t*, const char*, size_t);
using send_override_t = int (*)(httpd_handle_t, int, const char*, size_t, int);
esp_err_t httpd_sess_set_send_override(httpd_handle_t, int, send_override_t);
esp_err_t httpd_ws_send_frame(httpd_req_t*, httpd_ws_frame_t*);
esp_err_t httpd_ws_recv_frame(httpd_req_t*, httpd_ws_frame_t*, size_t);
esp_err_t httpd_queue_work(httpd_handle_t, void (*)(void*), void*);
