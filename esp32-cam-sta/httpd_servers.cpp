#include <Arduino.h>
#include "esp_http_server.h"
#include "camera.h"
#include <atomic>
#include <errno.h>
#include "lwip/sockets.h"
#include "config.h"
#include "secrets.h"
#include "httpd_servers.h"
#include "serial_mux.h"
#include "deck_html.h"
#include "video_diag.h"

static httpd_handle_t web_hd = NULL;
static httpd_handle_t stream_hd = NULL;

// Last time we served any client traffic (stream frame, capture, control, ws).
// A 32-bit millis() write is atomic on this MCU, so no lock is needed. The
// network deadman (servers_watchdog) uses it to detect a wedged stack.
static std::atomic<uint32_t> g_last_net{0};
static std::atomic<bool> camera_ready{false}, stream_active{false};
static std::atomic<uint32_t> last_capture{0}, last_send{0}, frame_seq{0};
static std::atomic<unsigned> capture_errors{0};
static SemaphoreHandle_t camera_mux = nullptr;
static uint32_t last_init_attempt = 0;

static bool camera_lock() {
  return camera_ready.load() && xSemaphoreTake(camera_mux, pdMS_TO_TICKS(150)) == pdTRUE;
}
static void camera_unlock() { xSemaphoreGive(camera_mux); }
void camera_runtime_init() {
  camera_mux = xSemaphoreCreateMutex();
  if (!camera_mux) { ESP.restart(); return; }
  last_init_attempt = millis();
  camera_ready.store(camera_init());
}
static inline void net_touch() { g_last_net.store(millis()); }

// True when the request arrived over the hotspot (192.168.4.0/24 peer).
static bool req_from_ap(httpd_req_t *req) {
  int fd = httpd_req_to_sockfd(req);
  struct sockaddr_storage ss;
  socklen_t n = sizeof(ss);
  if (getpeername(fd, (struct sockaddr *)&ss, &n) != 0) return false;
  uint32_t ip4 = 0;
  if (ss.ss_family == AF_INET) {
    ip4 = ((struct sockaddr_in *)&ss)->sin_addr.s_addr;
  } else if (ss.ss_family == AF_INET6) {
    struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&ss;
    const uint32_t *w = a6->sin6_addr.un.u32_addr;
    if (w[0] != 0 || w[1] != 0 || w[2] != lwip_htonl(0x0000FFFFUL)) return false;
    ip4 = w[3];
  }
  // network byte order: 192.168.4.x
  return (ip4 & 0x00FFFFFF) == ((4u << 16) | (168u << 8) | 192u);
}

static bool token_eq(const char *a, const char *b) {
  size_t la = strlen(a), lb = strlen(b);
  volatile size_t diff = la ^ lb;
  for (size_t i = 0; i < lb; i++) diff |= (uint8_t)(a[i < la ? i : 0] ^ b[i]);
  return diff == 0;
}

// Hotspot requests pass free; LAN requests need ?k=<ACCESS_TOKEN>.
static bool authorized(httpd_req_t *req) {
  if (req_from_ap(req)) return true;
  char q[160] = {0}, v[64] = {0};
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
      httpd_query_key_value(q, "k", v, sizeof(v)) == ESP_OK &&
      token_eq(v, ACCESS_TOKEN))
    return true;
  httpd_resp_set_status(req, "401 Unauthorized");
  httpd_resp_sendstr(req, "unauthorized");
  return false;
}

static esp_err_t index_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  return httpd_resp_send(req, (const char *)DECK_HTML_GZ, DECK_HTML_GZ_LEN);
}

static esp_err_t camera_unavailable(httpd_req_t *req) {
  httpd_resp_set_status(req, "503 Service Unavailable");
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, "camera unavailable or busy");
}
static esp_err_t capture_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  if (!camera_lock()) return camera_unavailable(req);
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) { ++capture_errors; camera_unlock(); return camera_unavailable(req); }
  capture_errors.store(0);
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  esp_err_t r = httpd_resp_send(req, (const char *)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  camera_unlock();
  if (r == ESP_OK) net_touch();
  return r;
}

static esp_err_t video_diag_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  return video_diag::response(req);
}

static esp_err_t health_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  char out[256]; const unsigned long now = millis();
  snprintf(out, sizeof(out),
      "{\"camera_ready\":%s,\"stream_active\":%s,\"capture_age_ms\":%lu,"
      "\"send_age_ms\":%lu,\"frames\":%lu,\"capture_errors\":%u,\"free_heap\":%u}",
      camera_ready.load() ? "true" : "false", stream_active.load() ? "true" : "false",
      now - last_capture.load(), now - last_send.load(), (unsigned long)frame_seq.load(),
      capture_errors.load(), (unsigned)ESP.getFreeHeap());
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_sendstr(req, out);
}

static esp_err_t control_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  char q[160] = {0}, var[24] = {0}, val[16] = {0};
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
      httpd_query_key_value(q, "var", var, sizeof(var)) != ESP_OK ||
      httpd_query_key_value(q, "val", val, sizeof(val)) != ESP_OK) {
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_sendstr(req, "need var and val");
  }
  char *end = nullptr;
  errno = 0;
  long v = strtol(val, &end, 10);
  if (errno || !*val || *end) { httpd_resp_set_status(req, "400 Bad Request"); return httpd_resp_sendstr(req, "invalid value"); }
  if (!camera_lock()) return camera_unavailable(req);
  sensor_t *s = esp_camera_sensor_get();
  if (!s) { camera_unlock(); return camera_unavailable(req); }
  int ok = -1;
  // Frame buffers are allocated for startup size; don't exceed it at runtime.
  if (!strcmp(var, "framesize") && v >= FRAMESIZE_QQVGA && v <= (psramFound() ? FRAMESIZE_VGA : FRAMESIZE_QVGA))
    ok = s->set_framesize(s, (framesize_t)v);
  else if (!strcmp(var, "quality") && v >= 14 && v <= 63) ok = s->set_quality(s, v);
  else if (!strcmp(var, "vflip") && (v == 0 || v == 1)) ok = s->set_vflip(s, v);
  else if (!strcmp(var, "hmirror") && (v == 0 || v == 1)) ok = s->set_hmirror(s, v);
  else if (!strcmp(var, "brightness") && v >= -2 && v <= 2) ok = s->set_brightness(s, v);
  camera_unlock();
  if (ok != 0) {
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_sendstr(req, "unsupported camera setting");
  }
  net_touch();
  return httpd_resp_sendstr(req, "ok");
}

#define BOUNDARY "frame"
static esp_err_t stream_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  if (!camera_ready.load()) return camera_unavailable(req);
  // One synchronous stream task owns the camera frames; browsers can fan out
  // on the host. A browser fetches this authenticated stream cross-port.
  httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=" BOUNDARY);
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  last_capture.store(millis()); last_send.store(millis()); stream_active.store(true);
  char hdr[128];
  esp_err_t result = ESP_FAIL;
  int64_t previous_stamp = -1;
  while (true) {
    if (!camera_lock()) { video_diag::miss(video_diag::Miss::Lock); delay(10); continue; }
    const int64_t get_start = video_diag::now_us();
    camera_fb_t *fb = esp_camera_fb_get();
    const int64_t get_end = video_diag::now_us();
    if (!fb) { video_diag::miss(video_diag::Miss::NullFrame); ++capture_errors; camera_unlock(); break; }
    const int64_t stamp = int64_t(fb->timestamp.tv_sec) * 1000000 + fb->timestamp.tv_usec;
    if (stamp == previous_stamp) {
      video_diag::miss(video_diag::Miss::Duplicate);
      esp_camera_fb_return(fb); camera_unlock(); ++capture_errors; delay(10);
      continue;
    }
    previous_stamp = stamp;
    capture_errors.store(0); last_capture.store(millis());
    const uint32_t seq = ++frame_seq;
    const uint32_t jpeg_bytes = static_cast<uint32_t>(fb->len);
    video_diag::acquired(seq, jpeg_bytes, stamp, get_start, get_end);
    size_t n = snprintf(hdr, sizeof(hdr),
        "\r\n--" BOUNDARY "\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\nX-Frame-Sequence: %lu\r\n\r\n",
        (unsigned)fb->len, (unsigned long)seq);
    const int64_t send_start = video_diag::now_us();
    const bool sent = n < sizeof(hdr) && httpd_resp_send_chunk(req, hdr, n) == ESP_OK &&
        httpd_resp_send_chunk(req, (const char *)fb->buf, fb->len) == ESP_OK;
    const int64_t send_end = video_diag::now_us();
    esp_camera_fb_return(fb); camera_unlock();
    video_diag::finished(sent, seq, jpeg_bytes, stamp, send_start, send_end);
    if (!sent) break;
    last_send.store(millis()); net_touch();
    delay(1); // allow a waiting capture/control task its turn
  }
  stream_active.store(false);
  return result; // close on broken pipe or camera failure, not a half-open chunked stream
}

static httpd_handle_t ws_hd = NULL;
static int ws_fds[4] = {-1, -1, -1, -1};
static portMUX_TYPE ws_mux = portMUX_INITIALIZER_UNLOCKED;

static void ws_track(int fd) {
  taskENTER_CRITICAL(&ws_mux);
  for (int i = 0; i < 4; i++) if (ws_fds[i] == -1) { ws_fds[i] = fd; break; }
  taskEXIT_CRITICAL(&ws_mux);
}
static void ws_untrack(int fd) {
  taskENTER_CRITICAL(&ws_mux);
  for (int i = 0; i < 4; i++) if (ws_fds[i] == fd) ws_fds[i] = -1;
  taskEXIT_CRITICAL(&ws_mux);
}

int ws_client_count() {
  int n = 0;
  taskENTER_CRITICAL(&ws_mux);
  for (int i = 0; i < 4; i++) if (ws_fds[i] != -1) n++;
  taskEXIT_CRITICAL(&ws_mux);
  return n;
}

static void ws_close_fn(httpd_handle_t hd, int fd) {
  (void)hd;
  ws_untrack(fd);
  serial_mux_client_closed(fd);
  close(fd);
}

static esp_err_t ws_handler(httpd_req_t *req) {
  if (req->method == HTTP_GET) {  // fires once, at handshake
    if (!req_from_ap(req)) {
      char q[160] = {0}, v[64] = {0};
      bool ok = httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
                httpd_query_key_value(q, "k", v, sizeof(v)) == ESP_OK &&
                token_eq(v, ACCESS_TOKEN);
      if (!ok) return ESP_FAIL;
    }
    ws_track(httpd_req_to_sockfd(req));
    net_touch();
    return ESP_OK;
  }
  httpd_ws_frame_t f = {};
  f.type = HTTPD_WS_TYPE_TEXT;
  if (httpd_ws_recv_frame(req, &f, 0) != ESP_OK) return ESP_FAIL;  // query length
  if (f.len == 0) return ESP_OK;
  if (f.len > 200) return ESP_FAIL;  // oversized: abort the upgrade/frame, forcing a clean close instead of leaving the payload unread and the stream desynced
  uint8_t buf[201] = {0};
  f.payload = buf;
  if (httpd_ws_recv_frame(req, &f, f.len) != ESP_OK) return ESP_FAIL;
  net_touch();  // a WS frame (e.g. the deck's 1 Hz heartbeat) arrived
  if (f.type != HTTPD_WS_TYPE_TEXT || !f.final || memchr(buf, 0, f.len)) return ESP_FAIL;
  if (!serial_mux_client_input((const char *)buf, httpd_req_to_sockfd(req))) {
    const char denied[] = "{pilot_busy}";
    httpd_ws_frame_t reply = {};
    reply.type = HTTPD_WS_TYPE_TEXT;
    reply.payload = (uint8_t *)denied;
    reply.len = sizeof(denied)-1;
    httpd_ws_send_frame(req, &reply);
  }
  return ESP_OK;
}

struct WsMsg { int fd; size_t len; char data[201]; };

static void ws_send_job(void *arg) {
  WsMsg *m = (WsMsg *)arg;
  // This job runs on the httpd task after ws_broadcast queued it. The fd may
  // have closed (and possibly been reused) in the interim, so only send if it
  // is still a live WebSocket client.
  if (httpd_ws_get_fd_info(ws_hd, m->fd) == HTTPD_WS_CLIENT_WEBSOCKET) {
    httpd_ws_frame_t f = {};
    f.type = HTTPD_WS_TYPE_TEXT;
    f.payload = (uint8_t *)m->data;
    f.len = m->len;
    httpd_ws_send_frame_async(ws_hd, m->fd, &f);
  }
  free(m);
}

void ws_broadcast(const char *json, size_t len) {
  if (!ws_hd || len > 200) return;
  int fds[4];
  taskENTER_CRITICAL(&ws_mux);
  for (int i = 0; i < 4; i++) fds[i] = ws_fds[i];
  taskEXIT_CRITICAL(&ws_mux);
  for (int i = 0; i < 4; i++) {
    if (fds[i] == -1) continue;
    WsMsg *m = (WsMsg *)malloc(sizeof(WsMsg));
    if (!m) return;
    m->fd = fds[i];
    m->len = len;
    memcpy(m->data, json, len);
    m->data[len] = 0;
    if (httpd_queue_work(ws_hd, ws_send_job, m) != ESP_OK) free(m);
  }
}

void servers_watchdog() {
  const uint32_t now = millis();
  if (!camera_ready.load() && now - last_init_attempt >= 5000) {
    last_init_attempt = now;
    camera_ready.store(camera_init());
  }
  // Video-specific health is completely independent of WebSocket heartbeat.
  // If the camera task is stuck holding a frame/lock, reboot rather than deinit
  // an in-use driver. UNO's independent lease will stop motion during reboot.
  if (capture_errors.load() >= 3 || (stream_active.load() &&
      ((uint32_t)(now - last_capture.load()) > FRAME_STALL_MS ||
       (uint32_t)(now - last_send.load()) > FRAME_STALL_MS))) {
    Serial.println("video watchdog: capture/send stalled, restarting");
    ESP.restart();
  }
  const uint32_t touched = g_last_net.load();
  if (ws_client_count() > 0 && touched && (uint32_t)(now - touched) > NET_STALL_MS) {
    Serial.println("net watchdog: no traffic, restarting");
    ESP.restart();
  }
}

void servers_init() {
  // LWIP has only CONFIG_LWIP_MAX_SOCKETS (16) total. Three servers at the
  // default max_open_sockets (7 each) oversubscribe it, which starves new
  // connections and makes the WS handshake time out intermittently. Cap each
  // pool to what it realistically needs, enable LRU purge so a full pool drops
  // its oldest idle socket instead of refusing the new one, and shorten the
  // recv/send wait so a stalled peer frees the server's task in ~2s not ~5s.
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.lru_purge_enable = true;
  cfg.recv_wait_timeout = 2;
  cfg.send_wait_timeout = 2;

  cfg.server_port = HTTP_PORT;
  cfg.ctrl_port = 32768;
  cfg.max_open_sockets = 3;  // deck + capture + control, all short-lived
  if (httpd_start(&web_hd, &cfg) == ESP_OK) {
    httpd_uri_t u = {};
    u.method = HTTP_GET;
    u.uri = "/video-diag"; u.handler = video_diag_handler; httpd_register_uri_handler(web_hd, &u);
    u.uri = "/";        u.handler = index_handler;   httpd_register_uri_handler(web_hd, &u);
    u.uri = "/capture"; u.handler = capture_handler; httpd_register_uri_handler(web_hd, &u);
    u.uri = "/control"; u.handler = control_handler; httpd_register_uri_handler(web_hd, &u);
    u.uri = "/health";  u.handler = health_handler;  httpd_register_uri_handler(web_hd, &u);
  }
  cfg.server_port = STREAM_PORT;
  cfg.ctrl_port = 32769;
  cfg.max_open_sockets = 2;  // one long-lived MJPEG viewer + a spare
  if (httpd_start(&stream_hd, &cfg) == ESP_OK) {
    httpd_uri_t u = {};
    u.method = HTTP_GET;
    u.uri = "/stream"; u.handler = stream_handler; httpd_register_uri_handler(stream_hd, &u);
  }
  cfg.server_port = WS_PORT;
  cfg.ctrl_port = 32770;
  cfg.max_open_sockets = 4;  // matches ws_fds[4]
  cfg.close_fn = ws_close_fn;
  if (httpd_start(&ws_hd, &cfg) == ESP_OK) {
    httpd_uri_t u = {};
    u.method = HTTP_GET;
    u.uri = "/ws";
    u.handler = ws_handler;
    u.is_websocket = true;
    httpd_register_uri_handler(ws_hd, &u);
  }
  if (!web_hd || !stream_hd || !ws_hd) Serial.println("HTTP startup failed; check socket budget");
}
