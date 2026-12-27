#include <Arduino.h>
#include <WiFi.h>
#include "config.h"
#include "serial_mux.h"
#include "httpd_servers.h"
#include "command_dispatch.h"
#include "cJSON.h"

// Port 100 binds to the hotspot address only: the ELEGOO app keeps its
// zero-auth contract, and the office LAN cannot reach this socket.
static NetworkServer tcp(IPAddress(192, 168, 4, 1), TCP_CMD_PORT);
static NetworkClient cmd_client;
static String rx_uno, rx_tcp;
static SemaphoreHandle_t tx_mux;
static constexpr int tcp_source = -2;
static bool legacy_owned=false;
// Stock heartbeat contract with the app
static unsigned long hb_sent_at = 0;
static uint8_t hb_missed = 0;
static bool hb_answered = true;

// Wire adapter only. Classification and bytes remain separate from scheduling.
namespace cd = command_dispatch;
static cd::Frame stop_frame(uint8_t opcode=100) {
  cd::Frame f;
  static constexpr char payload[]="{\"N\":100}";
  f.assign(cd::Kind::Stop,opcode,payload,sizeof(payload)-1);
  return f;
}
static cd::State dispatcher(stop_frame());
static_assert(DEADMAN_MS==cd::LeaseMs,"keep dispatcher lease in sync with config");

static bool number_in(cJSON *obj, const char *key, int lo, int hi) {
  auto *x = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsNumber(x) && x->valuedouble >= lo && x->valuedouble <= hi &&
         x->valuedouble == x->valueint;
}
static int number(cJSON *doc,const char *key) {
  const auto* x=cJSON_GetObjectItemCaseSensitive(doc,key);
  return x ? x->valueint : 0;
}
static cd::Frame parse_frame(const char *blob) {
  cd::Frame f;
  if(!blob)return f;
  if(!strcmp(blob,"{Heartbeat}")){f.kind=cd::Kind::Connectivity;return f;}
  const size_t len=strlen(blob);
  if(!len || len>cd::MaxPayload)return f;
  auto* doc=cJSON_ParseWithOpts(blob,nullptr,true);
  if(!doc||!cJSON_IsObject(doc)||!number_in(doc,"N",1,121)){cJSON_Delete(doc);return f;}
  const int n=number(doc,"N");
  f.opcode=uint8_t(n);
  cd::Kind kind=cd::Kind::Invalid;
  bool priority_stop=false;
  switch(n) {
    // The existing cockpit absolute both-track and rocker commands are
    // replaceable latest targets; other legacy motion commands retain order.
    case 1:case 2:case 3:case 4: kind=cd::Kind::DriveDiscrete;break;
    case 101: if(number_in(doc,"D1",1,3))kind=cd::Kind::DriveDiscrete;break;
    case 102:
      if(number_in(doc,"D1",1,9)) {
        kind=cd::Kind::DriveLatest;priority_stop=number(doc,"D1")==9;
      }
      break;
    case 120:
      if(number_in(doc,"D1",0,255)&&number_in(doc,"D2",0,2)&&
         number_in(doc,"D3",0,255)&&number_in(doc,"D4",0,2)) {
        kind=cd::Kind::DriveLatest;
        priority_stop=(!number(doc,"D1")||!number(doc,"D2"))&&
                      (!number(doc,"D3")||!number(doc,"D4"));
      }
      break;
    case 5:
      if(number_in(doc,"D1",1,3)&&number_in(doc,"D2",INT16_MIN,INT16_MAX))
        kind=number(doc,"D1")==1?cd::Kind::Pan:number(doc,"D1")==2?cd::Kind::Tilt:cd::Kind::Both;
      break;
    case 106: if(number_in(doc,"D1",1,5))kind=cd::Kind::CameraRelative;break;
    case 7:case 8:case 105: kind=cd::Kind::Light;break;
    case 21: if(number_in(doc,"D1",1,2))kind=cd::Kind::Query;break;
    case 22: if(number_in(doc,"D1",0,2))kind=cd::Kind::Query;break;
    case 23: kind=cd::Kind::Query;break;
    case 121: kind=cd::Kind::Keepalive;break;
    case 100: priority_stop=true;break;
    // Explicit clear/programming also cancels old targets; retain its
    // original N110 payload and tagged reply.
    case 110: kind=cd::Kind::Stop;break;
    default: break;
  }
  cJSON_Delete(doc);
  // Preserve the established neutral/STOP normalization.
  if(priority_stop)return stop_frame(uint8_t(n));
  if(kind!=cd::Kind::Invalid)f.assign(kind,uint8_t(n),blob,len);
  return f;
}

// Single writer task. Pace ordinary handoffs by byte time so the hardware
// FIFO does not fill with a backlog of old frames. Reserve room for canonical
// STOP; a frame already on the wire cannot be preempted. No socket calls here.
static uint32_t tx_at=0, tx_span=0;
static bool uart_write(const cd::Frame& f,bool urgent,uint32_t now) {
  if(!urgent && uint32_t(now-tx_at)<tx_span)return false;
  const int reserve=urgent?0:int(sizeof("{\"N\":100}")-1);
  if(Serial2.availableForWrite()<int(f.len)+reserve)return false;
  const uint32_t elapsed=uint32_t(now-tx_at);
  const uint32_t remaining=elapsed<tx_span?tx_span-elapsed:0;
  if(Serial2.write((const uint8_t*)f.bytes,f.len)!=f.len)return false;
  tx_at=millis();
  tx_span=remaining+(uint32_t(f.len)*10000u+UNO_BAUD-1)/UNO_BAUD+1;
  return true;
}
static void dispatch_task(void*) {
  const TickType_t period=pdMS_TO_TICKS(5)?pdMS_TO_TICKS(5):1;
  for(;;) {
    if(xSemaphoreTake(tx_mux,portMAX_DELAY)==pdTRUE) {
      const uint32_t now=millis();
      dispatcher.tick(now,[&](const cd::Frame& f,bool urgent){return uart_write(f,urgent,now);});
      xSemaphoreGive(tx_mux);
    }
    vTaskDelay(period);
  }
}
bool serial_mux_client_opened(int source,uint32_t generation) {
  if(!tx_mux||xSemaphoreTake(tx_mux,portMAX_DELAY)!=pdTRUE)return false;
  const bool ok=dispatcher.open(source,generation);
  xSemaphoreGive(tx_mux);return ok;
}
cd::Result serial_mux_client_input(const char *blob, int source) {
  const auto frame=parse_frame(blob);
  if(!tx_mux||xSemaphoreTake(tx_mux,portMAX_DELAY)!=pdTRUE)
    return {cd::Status::Busy,frame.opcode,0,0};
  auto result=dispatcher.submit(frame,source,millis());
  xSemaphoreGive(tx_mux);return result;
}
void serial_mux_client_closed(int source) {
  if(!tx_mux||xSemaphoreTake(tx_mux,portMAX_DELAY)!=pdTRUE)return;
  dispatcher.close(source);
  xSemaphoreGive(tx_mux);
}
cd::Metrics serial_mux_dispatch_metrics() {
  if(!tx_mux||xSemaphoreTake(tx_mux,portMAX_DELAY)!=pdTRUE)return {};
  auto m=dispatcher.metrics();xSemaphoreGive(tx_mux);return m;
}
bool serial_mux_dispatch_notice(cd::Notice& out) {
  if(!tx_mux||xSemaphoreTake(tx_mux,0)!=pdTRUE)return false;
  const bool got=dispatcher.notice(out);xSemaphoreGive(tx_mux);return got;
}
void serial_mux_init() {
  tx_mux = xSemaphoreCreateMutex();
  if (!tx_mux) { ESP.restart(); return; }
  Serial2.begin(UNO_BAUD, SERIAL_8N1, UNO_RX_PIN, UNO_TX_PIN);
  if(xTaskCreate(dispatch_task,"uart_dispatch",4096,nullptr,2,nullptr)!=pdPASS){ESP.restart();return;}
  rx_uno.reserve(200); rx_tcp.reserve(200);
  tcp.begin();
  tcp.setNoDelay(true);
}

void serial_mux_pump() {
  // Legacy TCP and cockpit WS share the same exclusion gate. Close rejected
  // connections rather than queueing an implicit takeover.
  if(legacy_owned && !cmd_client.connected()){
    cmd_client.stop();serial_mux_client_closed(tcp_source);operator_legacy_release();legacy_owned=false;
  }
  NetworkClient nc=tcp.accept();
  if(nc){
    IPAddress rip=nc.remoteIP();
    if(legacy_owned || rip[0]!=192 || rip[1]!=168 || rip[2]!=4 || !operator_legacy_claim())nc.stop();
    else if(!serial_mux_client_opened(tcp_source,0)){
      operator_legacy_release();nc.stop();
    }else{
      cmd_client=nc;legacy_owned=true;rx_tcp="";
      hb_missed=0;hb_answered=true;hb_sent_at=millis();
      Serial.println("[cmd client connected]");
    }
  }

  // Client bytes -> blobs (stock framing: reset on '{', strip spaces)
  for (int i=0; i<128 && cmd_client && cmd_client.connected() && cmd_client.available(); ++i) {
    char ch = cmd_client.read();
    if (ch == '{') rx_tcp = "{";
    else if (ch != ' ' && rx_tcp.length() && rx_tcp.length() < 200) rx_tcp += ch;
    if (ch == '}' && rx_tcp.length() > 1) {
      if (rx_tcp == "{Heartbeat}") {
        hb_answered = true; hb_missed = 0;
        serial_mux_client_input("{\"N\":121}", tcp_source);
      } else {
        serial_mux_client_input(rx_tcp.c_str(), tcp_source);
      }
      rx_tcp = "";
    }
  }

  // Stock heartbeat send + station-count watchdog
  if (cmd_client && cmd_client.connected()) {
    if (millis() - hb_sent_at > 1000) {
      cmd_client.print("{Heartbeat}");
      if (hb_answered) { hb_answered = false; hb_missed = 0; }
      else if (++hb_missed > 3) { cmd_client.stop(); }
      hb_sent_at = millis();
    }
    if (WiFi.softAPgetStationNum() == 0) cmd_client.stop();
  }

  if(legacy_owned && !cmd_client.connected()){
    cmd_client.stop();serial_mux_client_closed(tcp_source);operator_legacy_release();legacy_owned=false;
  }
  const bool now_connected=legacy_owned;

  // UNO bytes -> blobs -> sole controller (legacy app OR cockpit) and USB log
  for (int i=0; i<128 && Serial2.available(); ++i) {
    char ch = Serial2.read();
    if (ch == '{') rx_uno = "{";
    else if (rx_uno.length() && rx_uno.length() < 200) rx_uno += ch;
    if (ch == '}' && rx_uno.length() > 1) {
      if (now_connected) cmd_client.print(rx_uno);
      ws_broadcast(rx_uno.c_str(), rx_uno.length());
      Serial.print(rx_uno);
      rx_uno = "";
    }
  }

  // Publication runs outside the TX task and state lock. Generation is
  // attached at admission, never re-tagged when a later session connects.
  static uint32_t notice_at=0;
  if(uint32_t(millis()-notice_at)>=50) {
    notice_at=millis();cd::Notice notice;
    if(serial_mux_dispatch_notice(notice)) {
      char status[96];
      const int n=snprintf(status,sizeof(status),
        "{\"dispatch\":\"%s\",\"N\":%u,\"ticket\":%lu}",cd::name(notice.outcome),
        unsigned(notice.opcode),(unsigned long)notice.ticket);
      if(n>0&&size_t(n)<sizeof(status))ws_publish_dispatch(notice.generation,status,size_t(n));
    }
  }
}
