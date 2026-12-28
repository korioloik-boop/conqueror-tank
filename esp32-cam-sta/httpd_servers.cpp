#include <Arduino.h>
#include "esp_http_server.h"
#include "camera.h"
#include "esp_system.h"
#include "esp_attr.h"
#include "server_watchdog.h"
#include "operator_session.h"
#include "network_transport.h"
#include <atomic>
#include <errno.h>
#include "lwip/sockets.h"
#include "config.h"
#include "secrets.h"
#include "httpd_servers.h"
#include "serial_mux.h"
#include "deck_html.h"
#include "video_diag.h"
#include "wifi_setup_http.h"

static httpd_handle_t web_hd = NULL;
static httpd_handle_t stream_hd = NULL;

namespace wd = server_watchdog;
struct MillisClock { uint32_t operator()() const { return millis(); } };
struct WatchLock {
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  void lock() { portENTER_CRITICAL(&mux); }
  void unlock() { portEXIT_CRITICAL(&mux); }
};
static MillisClock watch_clock;
static WatchLock watch_lock;
static wd::State<MillisClock, WatchLock> watch(watch_clock, watch_lock);
static WatchLock session_lock;
static operator_session::State<MillisClock,WatchLock> session(watch_clock,session_lock);
RTC_NOINIT_ATTR static uint32_t restart_marker;
static wd::Reason previous_watchdog = wd::Reason::none;
static std::atomic<bool> camera_ready{false};
static std::atomic<uint32_t> frame_seq{0};
static SemaphoreHandle_t camera_mux = nullptr;
static uint32_t last_init_attempt = 0;
static bool servers_ready = false;  // loop task only
static uint32_t last_server_attempt = 0;
static uint32_t operator_seen_at = 0;
static std::atomic<uint32_t> server_retries{0};

static bool camera_lock() {
  return camera_ready.load() && xSemaphoreTake(camera_mux, pdMS_TO_TICKS(150)) == pdTRUE;
}
static void camera_unlock() { xSemaphoreGive(camera_mux); }
void camera_runtime_init() {
  previous_watchdog = wd::decode(restart_marker, esp_reset_reason() == ESP_RST_SW);
  restart_marker = 0;
  camera_mux = xSemaphoreCreateMutex();
  if (!camera_mux) { ESP.restart(); return; }
  last_init_attempt = millis();
  camera_ready.store(camera_init());
}
static esp_err_t served(esp_err_t result) {
  if (result == ESP_OK) watch.served();
  return result;
}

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
  char q[256] = {0}, v[64] = {0};
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
      httpd_query_key_value(q, "k", v, sizeof(v)) == ESP_OK &&
      token_eq(v, ACCESS_TOKEN))
    return true;
  httpd_resp_set_status(req, "401 Unauthorized");
  httpd_resp_sendstr(req, "unauthorized");
  return false;
}

static bool read_sid(httpd_req_t* req,char (&sid)[operator_session::IdLength+1]){
  char q[256]={};
  return httpd_req_get_url_query_str(req,q,sizeof(q))==ESP_OK &&
      httpd_query_key_value(q,"sid",sid,sizeof(sid))==ESP_OK && operator_session::validId(sid);
}
static esp_err_t session_conflict(httpd_req_t* req){
  httpd_resp_set_status(req,"409 Conflict");
  httpd_resp_set_hdr(req,"Cache-Control","no-store");
  httpd_resp_set_hdr(req,"Access-Control-Allow-Origin","*");
  return httpd_resp_sendstr(req,"active cockpit session required or another operator is connected");
}
struct HttpPermit {
  uint32_t token=0;
  explicit HttpPermit(httpd_req_t* req) {
    char sid[operator_session::IdLength+1]={};
    if(read_sid(req,sid))token=session.beginHttp(sid);
  }
  ~HttpPermit(){if(token)session.endHttp(token);}
};
struct StreamPermit {
  uint32_t token=0;
  explicit StreamPermit(httpd_req_t* req){
    char sid[operator_session::IdLength+1]={};
    if(read_sid(req,sid))token=session.beginStream(sid);
  }
  ~StreamPermit(){if(token)session.endStream(token);}
};
uint32_t operator_legacy_claim(){return session.openLegacy()?session.legacyToken():0;}
void operator_legacy_release(uint32_t generation){
  if(session.legacyToken()!=generation)return;
  const auto token=session.closingControl(operator_session::Legacy);
  if(token==generation)session.controlClosed(token);
}

static esp_err_t index_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  return served(httpd_resp_send(req, (const char *)DECK_HTML_GZ, DECK_HTML_GZ_LEN));
}

static esp_err_t camera_unavailable(httpd_req_t *req) {
  httpd_resp_set_status(req, "503 Service Unavailable");
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, "camera unavailable or busy");
}
static esp_err_t capture_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  HttpPermit permit(req); if(!permit.token)return session_conflict(req);
  if (!camera_lock()) return camera_unavailable(req);
  camera_fb_t *fb = esp_camera_fb_get();
  watch.snapshotResult(fb != nullptr);
  if (!fb) { camera_unlock(); return camera_unavailable(req); }
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  esp_err_t r = httpd_resp_send(req, (const char *)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  camera_unlock();
  return served(r);
}

static esp_err_t video_diag_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  HttpPermit permit(req); if(!permit.token)return session_conflict(req);
  return served(video_diag::response(req));
}

static esp_err_t dispatch_handler(httpd_req_t *req) {
  if(!authorized(req))return ESP_OK;
  HttpPermit permit(req);if(!permit.token)return session_conflict(req);
  const auto m=serial_mux_dispatch_metrics();
  char out[760];
  const int n=snprintf(out,sizeof(out),
    "{\"accepted\":%lu,\"busy\":%lu,\"invalid\":%lu,\"not_owner\":%lu,\"no_intent\":%lu,"
    "\"written\":%lu,\"superseded\":%lu,\"cancelled\":%lu,\"expired\":%lu,\"pending\":%u,"
    "\"high_water\":%u,\"stop_requests\":%lu,\"stop_written\":%lu,\"stop_pending\":%s,"
    "\"intent\":%s,\"motion_written\":%s,\"writer_waits\":%lu,\"last_written_ticket\":%lu,\"resent\":%lu,"
    "\"notices_dropped\":%lu,\"rejected_uno_firmware\":%lu,\"uno_firmware\":\"%s\"}",
    (unsigned long)m.accepted,(unsigned long)m.busy,(unsigned long)m.invalid,
    (unsigned long)m.not_owner,(unsigned long)m.no_intent,(unsigned long)m.written,
    (unsigned long)m.superseded,(unsigned long)m.cancelled,(unsigned long)m.expired,
    unsigned(m.pending),unsigned(m.high_water),(unsigned long)m.stop_requests,
    (unsigned long)m.stop_written,m.stop_pending?"true":"false",m.intent?"true":"false",
    m.motion_written?"true":"false",(unsigned long)m.writer_waits,
    (unsigned long)m.last_written_ticket,(unsigned long)m.resent,(unsigned long)m.notices_dropped,
    (unsigned long)m.uno_firmware,serial_mux_uno_firmware());
  if(n<0||size_t(n)>=sizeof(out))return ESP_FAIL;
  httpd_resp_set_type(req,"application/json");
  httpd_resp_set_hdr(req,"Cache-Control","no-store");
  return served(httpd_resp_sendstr(req,out));
}

static esp_err_t health_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  HttpPermit permit(req); if(!permit.token)return session_conflict(req);
  const auto h = watch.health();
  char out[448];
  snprintf(out, sizeof(out),
      "{\"camera_ready\":%s,\"stream_active\":%s,\"capture_age_ms\":%lu,"
      "\"send_age_ms\":%lu,\"frames\":%lu,\"capture_errors\":%lu,\"free_heap\":%u,"
      "\"ws_clients\":%u,\"ws_rx_age_ms\":%lu,\"last_watchdog_reset\":\"%s\",\"server_retries\":%lu}",
      camera_ready.load() ? "true" : "false", h.stream_active ? "true" : "false",
      (unsigned long)h.capture_age_ms, (unsigned long)h.send_age_ms,
      (unsigned long)frame_seq.load(), (unsigned long)h.capture_errors, (unsigned)ESP.getFreeHeap(),
      h.clients, (unsigned long)h.control_age_ms, wd::name(previous_watchdog),
      (unsigned long)server_retries.load());
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return served(httpd_resp_sendstr(req, out));
}

static esp_err_t control_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  HttpPermit permit(req); if(!permit.token)return session_conflict(req);
  char q[256] = {0}, var[24] = {0}, val[16] = {0};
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
  return served(httpd_resp_sendstr(req, "ok"));
}

#define BOUNDARY "frame"
static esp_err_t stream_handler(httpd_req_t *req) {
  if (!authorized(req)) return ESP_OK;
  StreamPermit permit(req); if(!permit.token)return session_conflict(req);
  if (!camera_ready.load()) return camera_unavailable(req);
  // One synchronous stream task owns the camera frames, for the current WS
  // session only. It drains before a different operator can be admitted.
  httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=" BOUNDARY);
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  const auto watch_token = watch.beginStream();
  char hdr[128];
  esp_err_t result = ESP_FAIL;
  int64_t previous_stamp = -1;
  while (session.streamLive(permit.token)) {
    if (!camera_lock()) { video_diag::miss(video_diag::Miss::Lock); delay(10); continue; }
    const int64_t get_start = video_diag::now_us();
    camera_fb_t *fb = esp_camera_fb_get();
    const int64_t get_end = video_diag::now_us();
    if (!fb) {
      video_diag::miss(video_diag::Miss::NullFrame);
      watch.captureProblem(watch_token, false);
      camera_unlock(); break;
    }
    if(!session.streamLive(permit.token)){esp_camera_fb_return(fb);camera_unlock();break;}
    const int64_t stamp = int64_t(fb->timestamp.tv_sec) * 1000000 + fb->timestamp.tv_usec;
    if (stamp == previous_stamp) {
      video_diag::miss(video_diag::Miss::Duplicate);
      watch.captureProblem(watch_token, true);
      esp_camera_fb_return(fb); camera_unlock(); delay(10);
      continue;
    }
    previous_stamp = stamp;
    watch.captured(watch_token);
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
    watch.sent(watch_token);
    delay(1); // allow a waiting capture/control task its turn
  }
  watch.endStream(watch_token);
  return result; // close on broken pipe or camera failure, not a half-open chunked stream
}

static std::atomic<httpd_handle_t> ws_hd{nullptr}; // read by the network worker
int ws_client_count() { return watch.health().clients; }

static esp_err_t ws_status(httpd_req_t* req,const char* text){
  httpd_ws_frame_t f={};
  f.type=HTTPD_WS_TYPE_TEXT;f.payload=(uint8_t*)text;f.len=strlen(text);
  return httpd_ws_send_frame(req,&f);
}
// A control socket's own protocol replies (including automatic ping/close
// frames) must not use a blocking send override either. HTTPD may send a
// frame header and payload separately: any short write invalidates framing.
static void retireSocket(int fd){
  const auto token=session.closingControl(fd);
  if(token)network_transport::closed(token);
  shutdown(fd,SHUT_RDWR);
}
static int ws_nonblocking_send(httpd_handle_t,int fd,const char* buf,size_t len,int flags){
  if(!len)return 0;
  if(network_transport::sendOnce(fd,buf,len,flags)==network_transport::Outcome::sent)return int(len);
  retireSocket(fd);
  return HTTPD_SOCK_ERR_FAIL;
}
static void ws_close_fn(httpd_handle_t hd, int fd) {
  (void)hd;
  const auto token=session.closingControl(fd);
  if(token){
    network_transport::closed(token);
    watch.closed(fd);
    serial_mux_client_closed(fd);
  }
  close(fd);
  if(token)session.controlClosed(token);
}

static esp_err_t ws_handler(httpd_req_t *req) {
  const int fd=httpd_req_to_sockfd(req);
  if (req->method == HTTP_GET) { // after the WebSocket upgrade
    // Do not admit or emit status to an unauthorized LAN client.
    if (!req_from_ap(req)) {
      char q[256] = {0}, v[64] = {0};
      if(httpd_req_get_url_query_str(req,q,sizeof(q))!=ESP_OK ||
         httpd_query_key_value(q,"k",v,sizeof(v))!=ESP_OK ||
         !token_eq(v,ACCESS_TOKEN))return ESP_FAIL;
    }
    if(httpd_sess_set_send_override(req->handle,fd,ws_nonblocking_send)!=ESP_OK)return ESP_FAIL;
    char sid[operator_session::IdLength+1]={};
    const auto token=read_sid(req,sid)?session.openWeb(fd,sid):0;
    if(!token){
      ws_status(req,"{session_busy}");
      return ESP_FAIL;
    }
    if(!serial_mux_client_opened(fd,token))return ESP_FAIL;
    watch.opened(fd);
    network_transport::opened(token,network_transport::Channel::web);
    return ws_status(req,"{link_up}");
  }
  const auto admitted=session.webToken(fd);
  if(!admitted)return ESP_FAIL;
  if(network_transport::webCloseRequested()==admitted){
    session.requestWebClose(admitted);network_transport::closed(admitted);return ESP_FAIL;
  }
  httpd_ws_frame_t f = {};
  f.type = HTTPD_WS_TYPE_TEXT;
  if (httpd_ws_recv_frame(req, &f, 0) != ESP_OK) return ESP_FAIL;  // query length
  if (f.len == 0) return ESP_OK;
  if (f.len > 200) return ESP_FAIL;  // oversized: abort the upgrade/frame, forcing a clean close instead of leaving the payload unread and the stream desynced
  uint8_t buf[201] = {0};
  f.payload = buf;
  if (httpd_ws_recv_frame(req, &f, f.len) != ESP_OK) return ESP_FAIL;
  if (f.type != HTTPD_WS_TYPE_TEXT || !f.final || memchr(buf, 0, f.len)) return ESP_FAIL;
  if(!session.received(fd))return ESP_FAIL;
  watch.received(fd);
  const auto generation=session.webToken(fd);
  if(!generation)return ESP_FAIL;
  network_transport::recordRx(generation);
  const auto result=serial_mux_client_input((const char*)buf,fd);
  if(result.status==command_dispatch::Status::Connectivity)return ESP_OK;
  network_transport::recordCommand(generation,result.accepted());
  char status[128];
  const int n=snprintf(status,sizeof(status),
    "{\"dispatch\":\"%s\",\"N\":%u,\"ticket\":%lu,\"replaced\":%u}",
    command_dispatch::name(result.status),unsigned(result.opcode),
    (unsigned long)result.ticket,unsigned(result.replaced));
  if(n<0||size_t(n)>=sizeof(status))return ESP_FAIL;
  // Admission status uses the same generation-tagged outbound queue.
  return network_transport::publishStatus(generation,status,size_t(n))?ESP_OK:ESP_FAIL;
}

static void ws_send_job(void* arg){
  const auto generation=uint32_t(uintptr_t(arg));
  network_transport::Message m;
  if(network_transport::takeWeb(generation,m)){
    const int fd=session.webFd(generation);
    if(fd<0)network_transport::completed(network_transport::Outcome::stale);
    else{
      // One complete unmasked frame, one nonblocking socket send, on the
      // socket-owning HTTPD task. No other writer can interleave WS frames.
      uint8_t wire[network_outbox::MaxPayload+4];
      const size_t n=network_outbox::webFrame(m,wire);
      auto outcome=n?network_transport::sendOnce(fd,wire,n):network_transport::Outcome::failed;
      if(outcome==network_transport::Outcome::sent)watch.served();
      // A zero-byte telemetry would-block is a bounded drop. Critical status
      // cannot be silently discarded; a partial frame always closes.
      if(outcome==network_transport::Outcome::failed ||
         (outcome==network_transport::Outcome::would_block&&m.status)){
        retireSocket(fd);outcome=network_transport::Outcome::failed;
      }
      network_transport::completed(outcome);
    }
  }
  network_transport::finishWebJob(generation);
}

static void session_shutdown_job(void* arg){
  const auto generation=uint32_t(uintptr_t(arg));
  const int fd=session.closingFd(generation);
  if(fd>=0 && shutdown(fd,SHUT_RDWR)!=0)session.retryJob(generation);
}

// Called from the network worker, not the UART/control or Arduino loop.
// Even posting HTTPD work (UDP control socket) cannot stall command intake.
void ws_network_pump(){
  if(!ws_hd)return;
  if(const auto requested=network_transport::webCloseRequested()){
    session.requestWebClose(requested);network_transport::closed(requested);
  }
  if(const auto expired=session.expireControl(6000))network_transport::closed(expired);
  if(const auto token=session.expiredJob(6000)){
    if(httpd_queue_work(ws_hd,session_shutdown_job,(void*)uintptr_t(token))!=ESP_OK)
      session.retryJob(token);
  }
  if(const auto job=network_transport::reserveWebJob()){
    if(httpd_queue_work(ws_hd,ws_send_job,(void*)uintptr_t(job))!=ESP_OK)
      network_transport::postingFailed(job);
  }
}

// Start one server with all its routes, or leave nothing behind. The handle is
// published last: the network worker must never see a half-built server.
template<class Handle, unsigned N>
static bool start_server(const char* name, Handle& slot, const httpd_config_t& cfg,
                         const httpd_uri_t (&uris)[N], esp_err_t (*more)(httpd_handle_t) = nullptr) {
  if (slot) return true;
  httpd_handle_t hd = nullptr;
  esp_err_t result = httpd_start(&hd, &cfg);
  if (result == ESP_OK) {
    for (const auto& u : uris)
      if (result == ESP_OK) result = httpd_register_uri_handler(hd, &u);
    if (result == ESP_OK && more) result = more(hd);
    if (result == ESP_OK) { slot = hd; return true; }
    httpd_stop(hd);
  }
  Serial.printf("HTTP server %s did not start: error 0x%x\n", name, (unsigned)result);
  return false;
}

static httpd_uri_t route(const char* uri, esp_err_t (*handler)(httpd_req_t*), bool websocket = false) {
  httpd_uri_t u = {};
  u.uri = uri; u.method = HTTP_GET; u.handler = handler; u.is_websocket = websocket;
  return u;
}

// Starts only the servers that are not running yet.
static bool start_missing_servers() {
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
  cfg.max_uri_handlers = 12;  // control, diagnostics and the isolated Wi-Fi setup pages
  cfg.ctrl_port = 32768;
  cfg.max_open_sockets = 3;  // deck + capture + control, all short-lived
  const httpd_uri_t web[] = {
    route("/video-diag", video_diag_handler), route("/", index_handler),
    route("/capture", capture_handler), route("/control", control_handler),
    route("/health", health_handler), route("/dispatch", dispatch_handler)};
  bool ok = start_server("web", web_hd, cfg, web, wifi_setup_register);

  // Never evict the admitted stream or control socket for an extra client.
  cfg.lru_purge_enable=false;
  cfg.server_port = STREAM_PORT;
  cfg.ctrl_port = 32769;
  cfg.max_open_sockets = 2;  // one long-lived MJPEG viewer + a spare
  const httpd_uri_t video[] = {route("/stream", stream_handler)};
  ok = start_server("stream", stream_hd, cfg, video) && ok;

  cfg.server_port = WS_PORT;
  cfg.ctrl_port = 32770;
  cfg.max_open_sockets = 4;  // matches the watchdog client table
  cfg.close_fn = ws_close_fn;
  const httpd_uri_t control[] = {route("/ws", ws_handler, true)};
  return start_server("control", ws_hd, cfg, control) && ok;
}

void servers_init() {
  last_server_attempt = operator_seen_at = millis();
  servers_ready = start_missing_servers();
}

static bool operator_present() { return watch.health().clients || session.legacyToken(); }

static void retry_servers(uint32_t now) {
  if (servers_ready) return;
  // Checked on every poll: a short visit between two retries counts too.
  if (operator_present()) operator_seen_at = now;
  if (now - last_server_attempt < SERVER_RETRY_MS) return;
  last_server_attempt = now;
  if (server_retries.load() != UINT32_MAX) ++server_retries;
  servers_ready = start_missing_servers();
  if (servers_ready) { Serial.println("HTTP servers recovered"); return; }
  // When its task cannot be created, ESP-IDF 5.4 leaves the server's sockets
  // open, so its port stays taken until a restart. Restart once at most, and
  // never under an operator or right after a dropped link, so that a cockpit can
  // reconnect: a partly working robot beats a reboot loop.
  if (server_retries.load() < SERVER_RETRIES_BEFORE_RESTART || previous_watchdog == wd::Reason::server_start ||
      operator_present() || now - operator_seen_at < SERVER_RESTART_IDLE_MS) return;
  restart_marker = wd::encode(wd::Reason::server_start);
  Serial.printf("server watchdog: %s, restarting\n", wd::name(wd::Reason::server_start));
  ESP.restart();
}

void servers_watchdog() {
  const uint32_t now = millis();
  // Invalidate idle control even if the network writer is stalled; the
  // worker posts the generation-checked actual shutdown independently.
  if(const auto requested=network_transport::webCloseRequested()){
    session.requestWebClose(requested);network_transport::closed(requested);
  }
  if(const auto expired=session.expireControl(6000))network_transport::closed(expired);
  if (!camera_ready.load() && now - last_init_attempt >= 5000) {
    last_init_attempt = now;
    camera_ready.store(camera_init());
  }
  retry_servers(now);
  const auto reason = watch.poll(FRAME_STALL_MS, NET_STALL_MS);
  if (reason != wd::Reason::none) {
    restart_marker = wd::encode(reason);
    Serial.printf("server watchdog: %s, restarting\n", wd::name(reason));
    ESP.restart();
  }
}
