#include <Arduino.h>
#include "lwip/sockets.h"
#include "mbedtls/base64.h"
// Pinned core 3.2.1 ships this C header without its own C++ linkage guard.
extern "C" {
#include "mbedtls/constant_time.h"
}
#include "cJSON.h"
#include "wifi_setup_http.h"
#include "wifi_form.h"
#include "wifi_setup_page.h"
#include "net.h"
#include "secrets.h"

namespace {
esp_err_t reply(httpd_req_t *r,const char *status,const char *msg) {
  httpd_resp_set_status(r,status);
  httpd_resp_set_type(r,"text/plain; charset=utf-8");
  return httpd_resp_sendstr(r,msg);
}
bool hdr(httpd_req_t *r,const char *name,char *value,size_t cap) {
  return httpd_req_get_hdr_value_str(r,name,value,cap)==ESP_OK;
}
bool authorized(httpd_req_t *r) {
  httpd_resp_set_hdr(r,"Cache-Control","no-store");
  httpd_resp_set_hdr(r,"Referrer-Policy","no-referrer");
  httpd_resp_set_hdr(r,"X-Content-Type-Options","nosniff");
  // Only serve the literal private hotspot endpoint. Do not rely on the peer's
  // subnet, the public deck's hotspot bypass, cookies, or a token in a URL.
  char host[32]={}; bool local=false;
  sockaddr_storage addr{}; socklen_t len=sizeof(addr);
  if (!getsockname(httpd_req_to_sockfd(r),reinterpret_cast<sockaddr *>(&addr),&len)) {
    const uint32_t ap=htonl(0xc0a80401U);
    if (addr.ss_family==AF_INET) local=reinterpret_cast<sockaddr_in *>(&addr)->sin_addr.s_addr==ap;
    if (addr.ss_family==AF_INET6) {
      auto &ip=reinterpret_cast<sockaddr_in6 *>(&addr)->sin6_addr;
      local=IN6_IS_ADDR_V4MAPPED(&ip) && ip.un.u32_addr[3]==ap;
    }
  }
  if (!local || !hdr(r,"Host",host,sizeof(host)) ||
      (strcmp(host,"192.168.4.1") && strcmp(host,"192.168.4.1:80"))) {
    reply(r,"403 Forbidden","Connect directly to the robot hotspot and open http://192.168.4.1/wifi/");
    return false;
  }
  if (!wifi_setup::token_ready(ACCESS_TOKEN)) {
    reply(r,"503 Service Unavailable","Set a private access token in the firmware first.");
    return false;
  }
  const unsigned char expected[]="admin:" ACCESS_TOKEN;
  char header[128]={};
  unsigned char decoded[96]={}; size_t written=0;
  if (hdr(r,"Authorization",header,sizeof(header)) && !strncmp(header,"Basic ",6) &&
      !mbedtls_base64_decode(decoded,sizeof(decoded),&written,
        reinterpret_cast<const unsigned char *>(header+6),strlen(header+6)) &&
      written==sizeof(expected)-1 && mbedtls_ct_memcmp(decoded,expected,written)==0) return true;
  httpd_resp_set_hdr(r,"WWW-Authenticate","Basic realm=\"Robot Wi-Fi setup\", charset=\"UTF-8\"");
  reply(r,"401 Unauthorized","Use admin and your access token; do not put it in the URL.");
  return false;
}
esp_err_t page(httpd_req_t *r) {
  if (!authorized(r)) return ESP_OK;
  httpd_resp_set_type(r,"text/html; charset=utf-8");
  httpd_resp_set_hdr(r,"Content-Security-Policy","default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; form-action 'none'; base-uri 'none'");
  return httpd_resp_sendstr(r,WIFI_SETUP_PAGE);
}
esp_err_t status_page(httpd_req_t *r) {
  if (!authorized(r)) return ESP_OK;
  SetupStatus s{}; net_get_status(s);
  cJSON *json=cJSON_CreateObject();
  bool ok=json && cJSON_AddStringToObject(json,"state",wifi_setup::label(s.state)) &&
    cJSON_AddBoolToObject(json,"pending",s.pending) && cJSON_AddBoolToObject(json,"scanning",s.scanning) &&
    cJSON_AddBoolToObject(json,"scan_failed",s.scan_failed) && cJSON_AddBoolToObject(json,"storage_error",s.storage_error);
  cJSON *list=ok ? cJSON_AddArrayToObject(json,"nearby") : nullptr;
  ok=list!=nullptr;
  for (uint8_t i=0; ok && i<s.count; ++i) {
    cJSON *item=cJSON_CreateString(s.names[i]);
    ok=item && cJSON_AddItemToArray(list,item);
    if (!ok) cJSON_Delete(item);
  }
  char *out=ok ? cJSON_PrintUnformatted(json) : nullptr;
  cJSON_Delete(json);
  if (!out) return reply(r,"503 Service Unavailable","No memory for status.");
  httpd_resp_set_type(r,"application/json");
  esp_err_t result=httpd_resp_sendstr(r,out); cJSON_free(out); return result;
}
esp_err_t change(httpd_req_t *r) {
  if (!authorized(r)) return ESP_OK;
  // Browser clients must explicitly send a same-origin custom header; cross-
  // origin preflights are not supported. Also check Origin when provided.
  char guard[8]={},type[64]={},origin[64]={};
  if (!hdr(r,"X-Wifi-Setup",guard,sizeof(guard)) || strcmp(guard,"1") ||
      (httpd_req_get_hdr_value_len(r,"Origin") &&
       (!hdr(r,"Origin",origin,sizeof(origin)) || (strcmp(origin,"http://192.168.4.1") &&
                                                   strcmp(origin,"http://192.168.4.1:80")))))
    return reply(r,"403 Forbidden","Use the robot setup page.");
  if (!hdr(r,"Content-Type",type,sizeof(type)) || strcmp(type,"application/x-www-form-urlencoded"))
    return reply(r,"415 Unsupported Media Type","Expected a setup form.");
  char body[384]; wifi_setup::Form f{};
  if (!r->content_len || r->content_len>sizeof(body)) return reply(r,"400 Bad Request","Invalid settings length.");
  size_t used=0; const uint32_t start=millis();
  while (used<r->content_len) {
    int got=httpd_req_recv(r,body+used,r->content_len-used);
    if (got<=0 || millis()-start>4500) return ESP_FAIL;
    used+=got;
  }
  if (!wifi_setup::parse(body,used,f)) return reply(r,"400 Bad Request","Invalid settings.");
  wifi_setup::Edit op;
  if (!strcmp(f.op,"station")) op=wifi_setup::Edit::station;
  else if (!strcmp(f.op,"hotspot")) op=wifi_setup::Edit::hotspot;
  else if (f.name[0] || f.key[0]) return reply(r,"400 Bad Request","Unexpected settings.");
  else if (!strcmp(f.op,"ap-only")) op=wifi_setup::Edit::ap_only;
  else if (!strcmp(f.op,"reset")) op=wifi_setup::Edit::reset;
  else if (!strcmp(f.op,"scan")) return net_request_scan() ? reply(r,"202 Accepted","Scanning.") :
    reply(r,"409 Conflict","Wait until association or the previous scan finishes.");
  else return reply(r,"400 Bad Request","Unknown setup action.");
  switch(net_submit(op,f.name,f.key)) {
    case SetupResult::ok: return reply(r,"202 Accepted","Saved. Applying settings.");
    case SetupResult::invalid: return reply(r,"400 Bad Request","Check SSID and password lengths.");
    case SetupResult::busy: return reply(r,"409 Conflict","Another change is in progress.");
    default: return reply(r,"503 Service Unavailable","Storage unavailable. Settings were not applied.");
  }
}
}
esp_err_t wifi_setup_register(httpd_handle_t h) {
  httpd_uri_t u{};
  esp_err_t result=ESP_OK;
  auto add=[&](const char *uri,httpd_method_t method,esp_err_t (*fn)(httpd_req_t *)){
    u.uri=uri; u.method=method; u.handler=fn;
    if(result==ESP_OK) result=httpd_register_uri_handler(h,&u);
  };
  add("/wifi/",HTTP_GET,page); add("/wifi/status",HTTP_GET,status_page); add("/wifi/action",HTTP_POST,change);
  return result;
}
