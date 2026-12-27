#pragma once
#include <stdint.h>
#include "esp_http_server.h"

namespace video_diag {
void init();
void periodic(); // optional, default no serial logging
int64_t now_us();
enum class Miss { Lock, NullFrame, Duplicate };
void miss(Miss why);
void acquired(uint32_t seq, uint32_t bytes, int64_t stamp, int64_t begin, int64_t end);
void finished(bool ok, uint32_t seq, uint32_t bytes, int64_t stamp, int64_t begin, int64_t end);
// Caller authenticates request before invoking.
esp_err_t response(httpd_req_t *req);
}
