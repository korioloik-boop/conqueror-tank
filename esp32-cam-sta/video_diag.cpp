#include "video_diag.h"
#include "video_diag_config.h"
#include "video_metrics.h"
#include "network_transport.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <inttypes.h>
#include <stdarg.h>

namespace video_diag {
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static Metrics m;
#if VIDEO_DIAG_PROFILE
static Timing capture_hook, send_hook;
static uint32_t prof_acq = 0, prof_send = 0;
#endif
static uint32_t associations = 0;
static uint32_t stream_stack_bytes = 0;
int64_t now_us() { return esp_timer_get_time(); }
void init() {
  WiFi.onEvent([](arduino_event_id_t) {
    portENTER_CRITICAL(&mux); ++associations; portEXIT_CRITICAL(&mux);
  }, ARDUINO_EVENT_WIFI_STA_CONNECTED);
}
void miss(Miss what) {
  portENTER_CRITICAL(&mux);
  if (what == Miss::Lock) ++m.lock_miss;
  else if (what == Miss::NullFrame) ++m.capture_fail;
  else ++m.duplicate;
  portEXIT_CRITICAL(&mux);
}
void acquired(uint32_t seq, uint32_t bytes, int64_t stamp, int64_t begin, int64_t end) {
#if VIDEO_DIAG_PROFILE
  const bool measure = (seq & 31u) == ((seq >> 5) & 31u);
  const int64_t start = measure ? now_us() : 0;
#endif
  portENTER_CRITICAL(&mux); m.acquire(seq, bytes, stamp, begin, end); portEXIT_CRITICAL(&mux);
#if VIDEO_DIAG_PROFILE
  if (measure) {
    const uint64_t dt = uint64_t(now_us() - start);
    portENTER_CRITICAL(&mux); capture_hook.add(dt); ++prof_acq; portEXIT_CRITICAL(&mux);
  }
#endif
}
void finished(bool ok, uint32_t seq, uint32_t bytes, int64_t stamp, int64_t begin, int64_t end) {
#if VIDEO_DIAG_PROFILE
  const bool measure = (seq & 31u) == ((seq >> 5) & 31u);
  const int64_t start = measure ? now_us() : 0;
#endif
  // Stack watermark can scan stack contents: sample infrequently outside the lock.
  const bool sample = (seq & 255u) == 1;
  const uint32_t hwm = sample ? uxTaskGetStackHighWaterMark(nullptr) : 0;
  portENTER_CRITICAL(&mux);
  m.finish(ok, seq, bytes, stamp, begin, end);
  if (sample) stream_stack_bytes = hwm;
  portEXIT_CRITICAL(&mux);
#if VIDEO_DIAG_PROFILE
  if (measure) {
    const uint64_t dt = uint64_t(now_us() - start);
    portENTER_CRITICAL(&mux); send_hook.add(dt); ++prof_send; portEXIT_CRITICAL(&mux);
  }
#endif
}
// Keep HTTP stack/scratch bounded: format one small fragment at a time.
// No formatting, heap walks, networking or logging in the metrics lock.
static esp_err_t chunk(httpd_req_t *req, const char* fmt, ...) {
  char b[352];
  va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
  if (n < 0 || size_t(n) >= sizeof(b)) return ESP_FAIL;
  return httpd_resp_send_chunk(req, b, static_cast<size_t>(n));
}
static esp_err_t timing(httpd_req_t *r, const char *name, const Timing &t) {
  return chunk(r, ",\"%s\":{\"sum_us\":%" PRIu64 ",\"last_us\":%" PRIu64 ",\"max_us\":%" PRIu64 "}",
               name,t.sum_us,t.last_us,t.max_us);
}
static esp_err_t ages(httpd_req_t *r, const char *name, const Age &a) {
  return chunk(r, ",\"%s\":{\"bins\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],\"unknown\":%" PRIu64 "}",
               name,a.buckets[0],a.buckets[1],a.buckets[2],a.buckets[3],a.buckets[4],a.buckets[5],a.unknown);
}
static esp_err_t heap(httpd_req_t *r, const char *name, uint32_t caps) {
  multi_heap_info_t h{}; heap_caps_get_info(&h, caps);
  return chunk(r, ",\"%s\":{\"free_bytes\":%u,\"min_free_bytes\":%u,\"largest_free_bytes\":%u}",
               name, unsigned(h.total_free_bytes), unsigned(h.minimum_free_bytes), unsigned(h.largest_free_block));
}
static esp_err_t networkFields(httpd_req_t* r){
  const auto n=network_transport::snapshot();
  if(chunk(r,",\"network\":{\"rx_age_ms\":%" PRId64 ",\"accept_age_ms\":%" PRId64
             ",\"reject_age_ms\":%" PRId64 ",\"rx\":%" PRIu32 ",\"accepted\":%" PRIu32
             ",\"rejected\":%" PRIu32,
           n.rx_age_ms,n.accept_age_ms,n.reject_age_ms,n.rx,n.accepted,n.rejected)!=ESP_OK)return ESP_FAIL;
  return chunk(r,",\"depth\":%u,\"high_water\":%u,\"enqueued\":%" PRIu32 ",\"sent\":%" PRIu32
                 ",\"dropped_full\":%" PRIu32 ",\"dropped_closed\":%" PRIu32 ",\"would_block\":%" PRIu32
                 ",\"failed\":%" PRIu32 ",\"status_full\":%" PRIu32 ",\"post_fail\":%" PRIu32
                 ",\"worker_stack_min_bytes\":%" PRIu32 "}",
               n.depth,n.high_water,n.enqueued,n.sent,n.dropped_full,n.dropped_closed,n.would_block,n.failed,n.status_full,n.post_fail,n.worker_stack_min_bytes);
}
esp_err_t response(httpd_req_t *r) {
  Metrics s; uint32_t assoc, stack; int64_t now;
#if VIDEO_DIAG_PROFILE
  Timing acq_hook, tx_hook; uint32_t n_acq, n_tx;
#endif
  portENTER_CRITICAL(&mux);
#if VIDEO_DIAG_PROFILE
  acq_hook=capture_hook; tx_hook=send_hook; n_acq=prof_acq; n_tx=prof_send;
#endif
  s = m; assoc = associations; stack = stream_stack_bytes; now = now_us();
  portEXIT_CRITICAL(&mux);
  const bool connected = WiFi.status() == WL_CONNECTED;
  char rssi[16] = "null";
  if (connected) snprintf(rssi, sizeof(rssi), "%d", int(WiFi.RSSI()));
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  if (chunk(r,"{\"version\":1,\"sample_us\":%" PRId64 ",\"captured\":%" PRIu64 ",\"sent\":%" PRIu64
            ",\"jpeg_bytes\":%" PRIu64 ",\"sent_bytes\":%" PRIu64 ",\"last_seq\":%u,\"last_sent_seq\":%u",
            now,s.captured,s.sent,s.jpeg_bytes,s.sent_bytes,unsigned(s.last_seq),unsigned(s.last_sent_seq)) != ESP_OK ||
      chunk(r,",\"last_capture_us\":%" PRId64 ",\"last_sent_us\":%" PRId64 ",\"capture_fail\":%" PRIu64
            ",\"duplicate\":%" PRIu64 ",\"lock_miss\":%" PRIu64 ",\"send_fail\":%" PRIu64,
            s.last_capture_us,s.last_sent_us,s.capture_fail,s.duplicate,s.lock_miss,s.send_fail) != ESP_OK ||
      timing(r,"capture",s.capture_call) != ESP_OK || timing(r,"send",s.send_call) != ESP_OK ||
      ages(r,"acquired_age",s.acquired_age) != ESP_OK || ages(r,"sent_age",s.sent_age) != ESP_OK ||
#if VIDEO_DIAG_PROFILE
      timing(r,"capture_hook",acq_hook) != ESP_OK || timing(r,"send_hook",tx_hook) != ESP_OK ||
      chunk(r,",\"capture_hook_samples\":%u,\"send_hook_samples\":%u",unsigned(n_acq),unsigned(n_tx)) != ESP_OK ||
#endif
      heap(r,"internal",MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != ESP_OK ||
      heap(r,"psram",MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != ESP_OK ||
      chunk(r,",\"http_stack_min_bytes\":%u,\"stream_stack_min_bytes\":%u,\"sta_associations\":%u,"
            "\"sta_reconnects\":%u,\"sta_rssi_dbm\":%s,\"reset_reason\":%d",
            unsigned(uxTaskGetStackHighWaterMark(nullptr)), unsigned(stack), unsigned(assoc),
            unsigned(assoc ? assoc-1 : 0), rssi, int(esp_reset_reason())) != ESP_OK ||
      networkFields(r)!=ESP_OK || chunk(r,"}")!=ESP_OK) return ESP_FAIL;
  return httpd_resp_send_chunk(r, nullptr, 0);
}
void periodic() {
#if VIDEO_DIAG_SERIAL_INTERVAL_MS > 0
  static uint32_t last = 0;
  const uint32_t now = millis();
  if (now - last < VIDEO_DIAG_SERIAL_INTERVAL_MS) return;
  last = now;
  uint64_t acq, sent, miss, fail;
  portENTER_CRITICAL(&mux);
  acq=m.captured; sent=m.sent; miss=m.capture_fail+m.duplicate; fail=m.send_fail;
  portEXIT_CRITICAL(&mux);
  Serial.printf("video t_ms=%u captured=%" PRIu64 " sent=%" PRIu64 " missed=%" PRIu64
                " send_fail=%" PRIu64 " heap=%u psram=%u\n", unsigned(now), acq,sent,miss,fail,
                unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)),
                unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)));
#endif
}
}
