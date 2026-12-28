// Drives the unmodified httpd_servers.cpp with controlled frames, clock and
// network. One scenario per process: the firmware keeps its state in statics.
#include "mock_sdk.h"
#include "camera.h"
#include "config.h"
#include "httpd_servers.h"
#include "network_transport.h"
#include "serial_mux.h"
#include "video_diag.h"
#include "wifi_setup_http.h"
#include <iostream>
#include <memory>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (0)

int64_t clock_us = 5000000;
Board ESP;
SerialOutput Serial;

// ---- Test controls --------------------------------------------------------
static bool camera_ok = true, psram = true, sensor_ok = true;
static int camera_inits = 0;
static int null_frames = 0, repeat_stamps = 0; // next N captures
static std::function<void()> on_capture, on_delay;
static std::function<bool(const httpd_req_t&, const std::string&)> on_send; // false: broken pipe
static int misses[3], sent_ok = 0, sent_failed = 0, acquired_frames = 0;
static std::vector<std::string> setting;

// ---- Clock and FreeRTOS ---------------------------------------------------
static int critical = 0;
static MockMutex camera_mutex;
static void outside_critical() { CHECK(critical == 0); }
void portENTER_CRITICAL(portMUX_TYPE*) { ++critical; }
void portEXIT_CRITICAL(portMUX_TYPE*) { CHECK(critical > 0); --critical; }
void delay(uint32_t ms) {
  outside_critical();
  clock_us += int64_t(ms) * 1000;
  if (on_delay) on_delay();
}
SemaphoreHandle_t xSemaphoreCreateMutex() { return &camera_mutex; }
int xSemaphoreTake(SemaphoreHandle_t m, uint32_t ticks) {
  outside_critical();
  if (m->taken) { clock_us += int64_t(ticks) * 1000; return pdFALSE; }
  m->taken = true;
  return pdTRUE;
}
void xSemaphoreGive(SemaphoreHandle_t m) { CHECK(m->taken); m->taken = false; }

// ---- Camera: two driver buffers, overwritten as soon as they are returned --
struct Buffer { camera_fb_t fb{}; std::vector<uint8_t> bytes; bool lent = false; };
static Buffer pool[2];
static unsigned captures = 0;
static int64_t last_stamp = 0;
bool psramFound() { return psram; }
bool camera_init() { ++camera_inits; return camera_ok; }
static int lent() { return int(pool[0].lent) + int(pool[1].lent); }
static std::string picture(unsigned n) {
  std::string s("\xff\xd8", 2);
  for (unsigned i = 0; i < 400 + n % 7; ++i) s += char('a' + (n + i) % 26);
  return s + std::string("\xff\xd9", 2);
}
camera_fb_t* esp_camera_fb_get() {
  outside_critical();
  CHECK(camera_mutex.taken);
  clock_us += 40000;
  if (on_capture) on_capture();
  if (null_frames) { --null_frames; return nullptr; }
  for (auto& b : pool) {
    if (b.lent) continue;
    const std::string data = picture(++captures);
    b.bytes.assign(data.begin(), data.end());
    b.lent = true;
    if (repeat_stamps) --repeat_stamps; else last_stamp = clock_us - 20000;
    b.fb.buf = b.bytes.data(); b.fb.len = b.bytes.size();
    b.fb.timestamp.tv_sec = last_stamp / 1000000;
    b.fb.timestamp.tv_usec = last_stamp % 1000000;
    return &b.fb;
  }
  CHECK(!"camera buffers leaked");
  return nullptr;
}
void esp_camera_fb_return(camera_fb_t* fb) {
  outside_critical();
  CHECK(camera_mutex.taken);
  for (auto& b : pool) if (&b.fb == fb) {
    CHECK(b.lent); // exactly once
    b.lent = false;
    for (auto& v : b.bytes) v = '#';
    return;
  }
  CHECK(!"unknown camera buffer");
}
template<int What> static int set(sensor_t*, int v) {
  CHECK(camera_mutex.taken);
  static const char* const names[] = {"quality", "vflip", "hmirror", "brightness"};
  setting.push_back(names[What] + std::string("=") + std::to_string(v));
  return 0;
}
static int set_size(sensor_t*, framesize_t v) {
  CHECK(camera_mutex.taken);
  setting.push_back("framesize=" + std::to_string(int(v)));
  return 0;
}
sensor_t* esp_camera_sensor_get() {
  static sensor_t s{set_size, set<0>, set<1>, set<2>, set<3>};
  return sensor_ok ? &s : nullptr;
}

// ---- HTTP server and sockets ----------------------------------------------
static std::vector<std::unique_ptr<MockServer>> servers;
static std::map<int, bool> lan_peer; // fd -> not on the hotspot
static std::vector<int> closed_fds;
static std::string ws_incoming;
static std::vector<std::pair<void (*)(void*), void*>> work;
int reset_reason = ESP_RST_POWERON;
static int start_calls = 0, failing_port = 0;
static std::string failing_uri;
esp_err_t httpd_stop(httpd_handle_t h) {
  for (auto it = servers.begin(); it != servers.end(); ++it)
    if (it->get() == h) { servers.erase(it); return ESP_OK; }
  CHECK(!"stopped an unknown server");
  return ESP_FAIL;
}
esp_err_t httpd_start(httpd_handle_t* h, const httpd_config_t* c) {
  ++start_calls;
  if (failing_port == c->server_port) return ESP_FAIL;
  for (auto& s : servers) CHECK(s->config.server_port != c->server_port); // the port is taken
  servers.emplace_back(new MockServer{*c, {}});
  *h = servers.back().get();
  return ESP_OK;
}
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t* u) {
  if (failing_uri == u->uri) return ESP_FAIL;
  h->uris[u->uri] = *u;
  CHECK(int(h->uris.size()) <= h->config.max_uri_handlers);
  return ESP_OK;
}
esp_err_t httpd_req_get_url_query_str(httpd_req_t* r, char* out, size_t n) {
  if (r->query.empty() || r->query.size() >= n) return ESP_FAIL;
  memcpy(out, r->query.c_str(), r->query.size() + 1);
  return ESP_OK;
}
esp_err_t httpd_query_key_value(const char* q, const char* key, char* out, size_t n) {
  const std::string all = std::string("&") + q + "&", want = std::string("&") + key + "=";
  const size_t at = all.find(want);
  if (at == std::string::npos) return ESP_FAIL;
  const size_t from = at + want.size();
  const std::string v = all.substr(from, all.find('&', from) - from);
  if (v.size() >= n) return ESP_FAIL;
  memcpy(out, v.c_str(), v.size() + 1);
  return ESP_OK;
}
int httpd_req_to_sockfd(httpd_req_t* r) { return r->fd; }
void httpd_resp_set_status(httpd_req_t* r, const char* s) { r->status = s; }
void httpd_resp_set_type(httpd_req_t* r, const char* s) { r->type = s; }
void httpd_resp_set_hdr(httpd_req_t* r, const char* k, const char* v) { r->headers[k] = v; }
esp_err_t httpd_resp_send(httpd_req_t* r, const char* s, size_t n) {
  outside_critical();
  const std::string data(s, n);
  ++r->sends;
  if (on_send && !on_send(*r, data)) return ESP_FAIL;
  r->body += data;
  return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t* r, const char* s) { return httpd_resp_send(r, s, strlen(s)); }
esp_err_t httpd_resp_send_chunk(httpd_req_t* r, const char* s, size_t n) { return httpd_resp_send(r, s, n); }
esp_err_t httpd_sess_set_send_override(httpd_handle_t, int, send_override_t) { return ESP_OK; }
esp_err_t httpd_ws_send_frame(httpd_req_t* r, httpd_ws_frame_t* f) {
  r->body.append(reinterpret_cast<char*>(f->payload), f->len);
  return ESP_OK;
}
esp_err_t httpd_ws_recv_frame(httpd_req_t*, httpd_ws_frame_t* f, size_t n) {
  f->final = true; f->type = HTTPD_WS_TYPE_TEXT; f->len = ws_incoming.size();
  if (n) memcpy(f->payload, ws_incoming.data(), n);
  return ESP_OK;
}
esp_err_t httpd_queue_work(httpd_handle_t, void (*fn)(void*), void* arg) {
  work.push_back({fn, arg});
  return ESP_OK;
}
int mock_getpeername(int fd, mock_sockaddr* out, mock_socklen_t*) {
  mock_sockaddr_in a{};
  a.sin_family = MOCK_AF_INET;
  // Network byte order: 192.168.1.9 on the LAN, 192.168.4.2 on the hotspot.
  a.sin_addr.s_addr = lwip_htonl(lan_peer[fd] ? 0xC0A80109u : 0xC0A80402u);
  memcpy(static_cast<void*>(out), &a, sizeof(a));
  return 0;
}
static MockServer& server(int port) {
  for (auto& s : servers) if (s->config.server_port == port) return *s;
  CHECK(!"no such server");
  return *servers[0];
}
int mock_close(int fd) { closed_fds.push_back(fd); return 0; }
// The real server notices the shutdown and then calls the close function.
int mock_shutdown(int fd, int) { server(WS_PORT).config.close_fn(&server(WS_PORT), fd); return 0; }

// ---- Neighbouring modules, tested elsewhere -------------------------------
namespace video_diag {
int64_t now_us() { return clock_us; }
void miss(Miss why) { ++misses[int(why)]; }
void acquired(uint32_t, uint32_t, int64_t, int64_t begin, int64_t end) { CHECK(end > begin); ++acquired_frames; }
void finished(bool ok, uint32_t, uint32_t, int64_t, int64_t, int64_t) {
  CHECK(!camera_mutex.taken); // bookkeeping does not extend the camera lock
  ++(ok ? sent_ok : sent_failed);
}
esp_err_t response(httpd_req_t* r) { return httpd_resp_sendstr(r, "{}"); }
}
namespace network_transport {
void opened(uint32_t, Channel) {}
void closed(uint32_t) {}
bool publishStatus(uint32_t, const char*, size_t) { return true; }
void recordRx(uint32_t) {}
void recordCommand(uint32_t, bool) {}
uint32_t webCloseRequested() { return 0; }
uint32_t reserveWebJob() { return 0; }
void postingFailed(uint32_t) {}
bool takeWeb(uint32_t, Message&) { return false; }
void finishWebJob(uint32_t) {}
void completed(Outcome) {}
Outcome sendOnce(int, const void*, size_t, int) { return Outcome::sent; }
}
bool serial_mux_client_opened(int, uint32_t) { return true; }
void serial_mux_client_closed(int) {}
command_dispatch::Result serial_mux_client_input(const char*, int) {
  return {command_dispatch::Status::Connectivity, 0, 0, 0};
}
command_dispatch::Metrics serial_mux_dispatch_metrics() { return {}; }
const char* serial_mux_uno_firmware() { return "matched"; }
esp_err_t wifi_setup_register(httpd_handle_t) { return failing_uri == "/wifi/" ? ESP_FAIL : ESP_OK; }

// ---- Client side ----------------------------------------------------------
static const std::string A(32, 'a'), B(32, 'b');
constexpr int CONTROL = 60, VIDEO = 50;
struct Reply { esp_err_t result; httpd_req_t req; };
static Reply get(int port, const std::string& path, const std::string& query, int fd = VIDEO) {
  Reply r{};
  r.req.handle = &server(port); r.req.fd = fd; r.req.query = query;
  CHECK(r.req.handle->uris.count(path));
  r.result = r.req.handle->uris[path].handler(&r.req);
  return r;
}
static bool control_open(const std::string& sid, int fd = CONTROL) {
  const auto r = get(WS_PORT, "/ws", "sid=" + sid, fd);
  CHECK(r.req.body == (r.result == ESP_OK ? "{link_up}" : "{session_busy}"));
  return r.result == ESP_OK;
}
static void control_close(int fd = CONTROL) { server(WS_PORT).config.close_fn(&server(WS_PORT), fd); }
static Reply stream(const std::string& sid) { return get(STREAM_PORT, "/stream", "sid=" + sid); }
static Reply snapshot(const std::string& sid) { return get(HTTP_PORT, "/capture", "sid=" + sid, VIDEO + 1); }
static bool is_picture(const std::string& s) { return s.compare(0, 2, "\xff\xd8") == 0; }
static void idle() { CHECK(lent() == 0); CHECK(!camera_mutex.taken); CHECK(critical == 0); }

struct Part { unsigned long sequence; std::string jpeg; };
// Strict reader of the wire format, as the browser and the proxy expect it.
static std::vector<Part> parts(const std::string& body) {
  std::vector<Part> out;
  for (size_t at = 0; at < body.size();) {
    const std::string start = "\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: ";
    CHECK(body.compare(at, start.size(), start) == 0);
    const size_t head = body.find("\r\n\r\n", at + 2);
    CHECK(head != std::string::npos);
    const size_t length = strtoul(body.c_str() + at + start.size(), nullptr, 10);
    const size_t seq = body.find("\r\nX-Frame-Sequence: ", at + 2);
    CHECK(seq < head);
    CHECK(head + 4 + length <= body.size());
    out.push_back({strtoul(body.c_str() + seq + 20, nullptr, 10), body.substr(head + 4, length)});
    at = head + 4 + length;
  }
  return out;
}
// Close the control socket once N pictures have been sent.
static void disconnect_after(int pictures) {
  on_send = [pictures, n = 0](const httpd_req_t&, const std::string& s) mutable {
    if (is_picture(s) && ++n == pictures) control_close();
    return true;
  };
}
static void boot() {
  camera_runtime_init();
  servers_init();
  CHECK(servers.size() == 3);
}

// ---- Scenarios ------------------------------------------------------------
static void transfer_and_reconnect() {
  boot();
  unsigned long previous = 0;
  unsigned picture_number = 0;
  for (const auto& sid : {A, B, A}) {
    CHECK(control_open(sid));
    disconnect_after(5);
    const auto r = stream(sid);
    CHECK(r.result == ESP_FAIL); // tells the server to close the socket
    CHECK(r.req.type == "multipart/x-mixed-replace;boundary=frame");
    CHECK(r.req.headers.at("Cache-Control") == "no-store");
    CHECK(r.req.headers.at("Access-Control-Allow-Origin") == "*");
    const auto got = parts(r.req.body);
    CHECK(got.size() == 5);
    for (const auto& p : got) {
      CHECK(p.sequence == ++previous);
      CHECK(p.jpeg == picture(++picture_number));
    }
    idle();
  }
  CHECK(acquired_frames == 15 && sent_ok == 15 && sent_failed == 0);
  CHECK(closed_fds.size() == 3 && ws_client_count() == 0);
  clock_us += 60 * int64_t(1000000);
  servers_watchdog(); // a finished stream has no deadline
  CHECK(ESP.restarts == 0);
}
static void access() {
  boot();
  for (const char* path : {"/capture", "/control", "/health", "/video-diag", "/dispatch"}) {
    CHECK(get(HTTP_PORT, path, "sid=" + A).req.status == "409 Conflict");
  }
  CHECK(stream(A).req.status == "409 Conflict");
  CHECK(control_open(A));
  CHECK(!control_open(B, CONTROL + 1));
  CHECK(stream(B).req.status == "409 Conflict");
  CHECK(snapshot(B).req.status == "409 Conflict");
  lan_peer[VIDEO] = lan_peer[VIDEO + 1] = true;
  CHECK(stream(A).req.status == "401 Unauthorized");
  CHECK(snapshot(A).req.status == "401 Unauthorized");
  CHECK(snapshot(A + "&k=wrong").req.status == "401 Unauthorized");
  CHECK(captures == 0);
  CHECK(snapshot(A + "&k=" TEST_TOKEN).req.status == "200 OK");
  idle();
}
static void broken_pipe() {
  boot();
  CHECK(control_open(A));
  // The viewer disappears in the part header, then in the picture itself.
  for (const int fail_at : {3, 4}) {
    int n = 0;
    on_send = [&](const httpd_req_t&, const std::string&) { return ++n != fail_at; };
    const auto r = stream(A);
    CHECK(r.result == ESP_FAIL && r.req.sends == fail_at);
    idle();
  }
  CHECK(sent_ok == 2 && sent_failed == 2);
  // The same cockpit session can reopen its video.
  disconnect_after(2);
  CHECK(parts(stream(A).req.body).size() == 2);
  idle();
}
static void capture_failure() {
  boot();
  CHECK(control_open(A));
  for (int i = 1; i <= 3; ++i) {
    null_frames = 1;
    CHECK(stream(A).req.body.empty());
    CHECK(misses[int(video_diag::Miss::NullFrame)] == i);
    idle();
    servers_watchdog();
    CHECK(ESP.restarts == (i == 3 ? 1 : 0));
  }
  CHECK(Serial.last == "camera_errors");
}
static void capture_recovery() {
  boot();
  CHECK(control_open(A));
  for (int i = 0; i < 6; ++i) { // a good picture in between resets the count
    null_frames = i % 2 ? 0 : 1;
    if (null_frames) on_send = nullptr;
    else on_send = [](const httpd_req_t&, const std::string&) { return false; };
    stream(A);
    idle();
    servers_watchdog();
  }
  CHECK(ESP.restarts == 0);
}
static void repeated_picture() {
  boot();
  CHECK(control_open(A));
  on_send = [n = 0](const httpd_req_t&, const std::string& s) mutable {
    if (is_picture(s) && ++n == 1) repeat_stamps = 3;
    if (n == 2 && is_picture(s)) control_close();
    return true;
  };
  const auto got = parts(stream(A).req.body);
  CHECK(got.size() == 2 && got[0].jpeg == picture(1) && got[1].jpeg == picture(5));
  CHECK(got[1].sequence == got[0].sequence + 1);
  CHECK(misses[int(video_diag::Miss::Duplicate)] == 3);
  idle();
}
static void disconnect_during_capture() {
  boot();
  CHECK(control_open(A));
  on_capture = [] { if (captures == 2) control_close(); };
  CHECK(parts(stream(A).req.body).size() == 2); // the third is returned unsent
  CHECK(captures == 3);
  idle();
}
static void one_stream_and_drained_handover() {
  boot();
  CHECK(control_open(A));
  bool checked = false;
  on_send = [&](const httpd_req_t& r, const std::string& s) {
    if (!is_picture(s) || r.type.compare(0, 9, "multipart") || checked) return true;
    checked = true;
    CHECK(stream(A).req.status == "409 Conflict");
    control_close();
    CHECK(!control_open(B, CONTROL + 1)); // the picture is still being sent
    return true;
  };
  CHECK(parts(stream(A).req.body).size() == 1);
  CHECK(checked);
  idle();
  CHECK(control_open(B, CONTROL + 1));
}
static void snapshots() {
  boot();
  CHECK(control_open(A));
  auto r = snapshot(A);
  CHECK(r.result == ESP_OK && r.req.type == "image/jpeg" && r.req.body == picture(1));
  CHECK(r.req.headers.at("Cache-Control") == "no-store");
  idle();
  null_frames = 1;
  CHECK(snapshot(A).req.status == "503 Service Unavailable");
  idle();
  on_send = [](const httpd_req_t&, const std::string&) { return false; };
  CHECK(snapshot(A).result == ESP_FAIL);
  idle();
  on_send = nullptr;
  camera_mutex.taken = true;
  CHECK(snapshot(A).req.status == "503 Service Unavailable");
  camera_mutex.taken = false;
  // Between two stream pictures, without disturbing the stream.
  int taken = 0;
  on_delay = [&] {
    if (++taken == 1) CHECK(is_picture(snapshot(A).req.body));
    if (taken == 2) control_close();
  };
  CHECK(parts(stream(A).req.body).size() == 2);
  idle();
}
static void busy_camera() {
  boot();
  CHECK(control_open(A));
  camera_mutex.taken = true;
  int waits = 0;
  on_delay = [&] { if (++waits == 3) camera_mutex.taken = false; };
  disconnect_after(2);
  CHECK(parts(stream(A).req.body).size() == 2);
  CHECK(misses[int(video_diag::Miss::Lock)] == 3);
  idle();
}
static void stalled(bool capture) {
  boot();
  CHECK(control_open(A));
  const auto stall = [] {
    clock_us += (FRAME_STALL_MS - 100) * int64_t(1000);
    servers_watchdog();
    CHECK(ESP.restarts == 0);
    clock_us += 200 * 1000;
    servers_watchdog();
    CHECK(ESP.restarts == 1);
    control_close();
  };
  if (capture) on_capture = stall;
  else on_send = [&](const httpd_req_t&, const std::string& s) { if (is_picture(s)) stall(); return true; };
  stream(A);
  CHECK(Serial.last == (capture ? "capture_timeout" : "send_timeout"));
  idle();
}
static void idle_control_expires() {
  boot();
  CHECK(control_open(A));
  int pictures = 0;
  on_send = [&](const httpd_req_t&, const std::string& s) {
    if (is_picture(s) && ++pictures == 3) { clock_us += 6000 * 1000; servers_watchdog(); }
    CHECK(pictures <= 3);
    return true;
  };
  CHECK(parts(stream(A).req.body).size() == 3); // video alone does not keep a session
  idle();
  CHECK(!control_open(B, CONTROL + 1));
  ws_network_pump();
  CHECK(work.size() == 1);
  work[0].first(work[0].second);
  CHECK(closed_fds == std::vector<int>{CONTROL});
  CHECK(control_open(B, CONTROL + 1));
}
static void camera_retry() {
  camera_ok = false;
  boot();
  CHECK(control_open(A));
  CHECK(stream(A).req.status == "503 Service Unavailable");
  CHECK(snapshot(A).req.status == "503 Service Unavailable");
  CHECK(captures == 0);
  camera_ok = true;
  servers_watchdog();
  CHECK(camera_inits == 1); // not a busy loop
  clock_us += 5000 * 1000;
  servers_watchdog();
  CHECK(camera_inits == 2);
  CHECK(is_picture(snapshot(A).req.body));
  idle();
}
static void camera_settings() {
  boot();
  CHECK(control_open(A));
  const auto change = [](const std::string& var, const std::string& val) {
    const auto status = get(HTTP_PORT, "/control", "sid=" + A + "&var=" + var + "&val=" + val).req.status;
    idle();
    return status;
  };
  for (const auto& ok : {std::make_pair("quality", "14"), {"vflip", "1"}, {"hmirror", "0"},
                         {"brightness", "-2"}, {"framesize", "8"}})
    CHECK(change(ok.first, ok.second) == "200 OK");
  const std::vector<std::string> expected{"quality=14", "vflip=1", "hmirror=0", "brightness=-2", "framesize=8"};
  CHECK(setting == expected);
  for (const auto& bad : {std::make_pair("quality", "13"), {"quality", "64"}, {"vflip", "2"}, {"brightness", "3"},
                          {"framesize", "9"}, {"quality", "20x"}, {"quality", ""}, {"unknown", "1"}})
    CHECK(change(bad.first, bad.second) == "400 Bad Request");
  psram = false; // smaller startup buffers
  CHECK(change("framesize", "8") == "400 Bad Request");
  CHECK(setting == expected);
  sensor_ok = false;
  CHECK(change("vflip", "0") == "503 Service Unavailable");
}
static void server_limits() {
  boot();
  int sockets = 0;
  for (const auto& s : servers) sockets += s->config.max_open_sockets + 1; // plus the listener
  CHECK(sockets <= 16 - 3); // CONFIG_LWIP_MAX_SOCKETS less the three control sockets
  CHECK(!server(STREAM_PORT).config.lru_purge_enable);
  CHECK(!server(WS_PORT).config.lru_purge_enable);
  CHECK(server(WS_PORT).config.close_fn != nullptr);
}
// One retry interval, polled as often as loop() would.
static void retry_interval() {
  for (int i = 0; i < 10; ++i) { clock_us += SERVER_RETRY_MS * int64_t(100); servers_watchdog(); }
}
static bool running(int port) {
  for (auto& s : servers) if (s->config.server_port == port) return true;
  return false;
}
static void server_start_retry(int port) {
  failing_port = port;
  camera_runtime_init();
  servers_init();
  CHECK(servers.size() == 2 && !running(port) && start_calls == 3);
  CHECK(Serial.last == (port == HTTP_PORT ? "web" : port == STREAM_PORT ? "stream" : "control"));
  ws_network_pump(); // no control server yet
  servers_watchdog();
  CHECK(start_calls == 3); // not a busy loop
  retry_interval();
  CHECK(start_calls == 4); // the two running servers are left alone
  failing_port = 0;
  retry_interval();
  CHECK(start_calls == 5 && servers.size() == 3 && running(port));
  retry_interval();
  CHECK(start_calls == 5 && ESP.restarts == 0);
  CHECK(control_open(A));
  CHECK(get(HTTP_PORT, "/health", "sid=" + A).req.body.find("\"server_retries\":2}") != std::string::npos);
  disconnect_after(2);
  CHECK(parts(stream(A).req.body).size() == 2);
}
static void partial_server_start() {
  // A server without all its routes is stopped, then started again complete.
  camera_runtime_init();
  failing_uri = "/dispatch";
  servers_init();
  CHECK(servers.size() == 2 && !running(HTTP_PORT));
  failing_uri = "/wifi/";
  retry_interval();
  CHECK(servers.size() == 2 && !running(HTTP_PORT));
  failing_uri.clear();
  retry_interval();
  CHECK(servers.size() == 3 && server(HTTP_PORT).uris.count("/dispatch"));
}
static void server_restart_once() {
  failing_port = STREAM_PORT;
  camera_runtime_init();
  servers_init();
  CHECK(control_open(A));
  for (int i = 0; i < SERVER_RETRIES_BEFORE_RESTART + 2; ++i) {
    retry_interval();
    httpd_req_t message{}; // an operator who is still there
    message.method = HTTP_GET + 1; message.fd = CONTROL; message.handle = &server(WS_PORT);
    ws_incoming = "{Heartbeat}";
    CHECK(server(WS_PORT).uris["/ws"].handler(&message) == ESP_OK);
    CHECK(ESP.restarts == 0);
  }
  // A dropped link leaves time to reconnect; the countdown then starts again.
  control_close();
  for (int i = 0; i < 5; ++i) retry_interval();
  CHECK(ESP.restarts == 0);
  CHECK(control_open(A));
  servers_watchdog();
  control_close();
  for (int i = 0; i < 5; ++i) retry_interval();
  CHECK(ESP.restarts == 0);
  // The stock app is an operator as well.
  const uint32_t app = operator_legacy_claim();
  CHECK(app);
  for (int i = 0; i < 8; ++i) retry_interval();
  CHECK(ESP.restarts == 0);
  operator_legacy_release(app);
  for (int i = 0; i < 5; ++i) retry_interval();
  CHECK(ESP.restarts == 0);
  retry_interval();
  CHECK(ESP.restarts == 1 && Serial.last == "server_start");
  // The next boot sees the retained marker: it keeps trying without a reboot loop.
  reset_reason = ESP_RST_SW;
  camera_runtime_init();
  for (int i = 0; i < SERVER_RETRIES_BEFORE_RESTART + 2; ++i) retry_interval();
  CHECK(ESP.restarts == 1);
  failing_port = 0;
  retry_interval();
  CHECK(servers.size() == 3);
}

int main(int argc, char** argv) {
  const std::map<std::string, std::function<void()>> all{
    {"transfer_and_reconnect", transfer_and_reconnect}, {"access", access},
    {"broken_pipe", broken_pipe}, {"capture_failure", capture_failure},
    {"capture_recovery", capture_recovery}, {"repeated_picture", repeated_picture},
    {"disconnect_during_capture", disconnect_during_capture},
    {"one_stream_and_drained_handover", one_stream_and_drained_handover},
    {"snapshots", snapshots}, {"busy_camera", busy_camera},
    {"capture_stall", [] { stalled(true); }}, {"send_stall", [] { stalled(false); }},
    {"idle_control_expires", idle_control_expires}, {"camera_retry", camera_retry},
    {"camera_settings", camera_settings}, {"server_limits", server_limits},
    {"web_server_retry", [] { server_start_retry(HTTP_PORT); }},
    {"stream_server_retry", [] { server_start_retry(STREAM_PORT); }},
    {"control_server_retry", [] { server_start_retry(WS_PORT); }},
    {"partial_server_start", partial_server_start},
    {"server_restart_once", server_restart_once}};
  if (argc == 1) { for (const auto& s : all) std::cout << s.first << '\n'; return 0; }
  CHECK(all.count(argv[1]));
  all.at(argv[1])();
  return 0;
}
