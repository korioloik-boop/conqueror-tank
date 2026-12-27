#include "video_diag.h"
#include <cassert>
#include <iostream>
Radio WiFi;
TestSerial Serial;
static void print_snapshot() {
  httpd_req_t req; assert(video_diag::response(&req)==ESP_OK && req.ended);
  assert(req.type=="application/json" && req.cache=="no-store");
  std::cout << req.body << '\n';
}
int main() {
  using namespace video_diag;
  init(); print_snapshot();
  WiFi.online=true; WiFi.cb(1); WiFi.cb(1);
  miss(Miss::Lock); miss(Miss::Duplicate); miss(Miss::NullFrame);
  acquired(1,111,1000,1050,1100); finished(true,1,111,1000,1101,1200);
  acquired(33,222,2000,2050,2110); finished(false,33,222,2000,2111,2230);
  periodic(); print_snapshot();
  httpd_req_t broken; broken.fail_after=2;
  assert(response(&broken)==ESP_FAIL && !broken.ended);
}
