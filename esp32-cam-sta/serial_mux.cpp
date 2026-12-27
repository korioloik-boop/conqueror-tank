#include <Arduino.h>
#include "config.h"
#include "serial_mux.h"
#include "network_transport.h"
#include "command_dispatch.h"
#include "manual_motion_wire.h"
#include "camera_intent_wire.h"
#include "cJSON.h"

static String rx_uno;
static uint32_t rx_generation=0;
static SemaphoreHandle_t tx_mux;

// Wire adapter only. Classification and bytes remain separate from scheduling.
namespace cd = command_dispatch;
static cd::Frame stop_frame(uint8_t opcode=100) {
  cd::Frame f;
  static constexpr char payload[]="{\"N\":100}";
  f.assign(cd::Kind::Stop,opcode,payload,sizeof(payload)-1);
  return f;
}
static constexpr char driveNeutralBytes[]="{\"N\":122,\"D1\":0,\"D2\":0}";
static constexpr char cameraNeutralBytes[]="{\"N\":123,\"D1\":0,\"D2\":0}";
static cd::Frame drive_neutral_frame() {
  cd::Frame f;f.assign(cd::Kind::DriveNeutral,manual_motion_wire::Opcode,driveNeutralBytes,sizeof(driveNeutralBytes)-1);return f;
}
static cd::Frame camera_neutral_frame() {
  cd::Frame f;f.assign(cd::Kind::CameraNeutral,camera_intent_wire::Opcode,cameraNeutralBytes,sizeof(cameraNeutralBytes)-1);return f;
}
static cd::State dispatcher(stop_frame(),drive_neutral_frame(),camera_neutral_frame());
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
  if(!doc||!cJSON_IsObject(doc)||!number_in(doc,"N",1,camera_intent_wire::Opcode)){cJSON_Delete(doc);return f;}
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
      // Optional G is an opaque per-command hint interpreted by UNO, not a
      // transport mode. Neutral must still normalize to the existing STOP.
      if(number_in(doc,"D1",0,255)&&number_in(doc,"D2",0,2)&&
         number_in(doc,"D3",0,255)&&number_in(doc,"D4",0,2)) {
        kind=cd::Kind::DriveLatest;
        priority_stop=(!number(doc,"D1")||!number(doc,"D2"))&&
                      (!number(doc,"D3")||!number(doc,"D4"));
      }
      break;
    case manual_motion_wire::Opcode: {
      const auto input = manual_motion_wire::classify(
        number_in(doc,"D1",-manual_motion_wire::Scale,manual_motion_wire::Scale) &&
        number_in(doc,"D2",-manual_motion_wire::Scale,manual_motion_wire::Scale),
        number(doc,"D1"), number(doc,"D2"));
      if(input != manual_motion_wire::Kind::Invalid) {
        kind=input==manual_motion_wire::Kind::Neutral?cd::Kind::DriveNeutral:cd::Kind::DriveLatest;
      }
      break;
    }
    case camera_intent_wire::Opcode: {
      const auto input=camera_intent_wire::classify(
        number_in(doc,"D1",-1,1)&&number_in(doc,"D2",-1,1),number(doc,"D1"),number(doc,"D2"));
      if(input!=camera_intent_wire::Kind::Invalid)
        kind=input==camera_intent_wire::Kind::Neutral?cd::Kind::CameraNeutral:cd::Kind::CameraLatest;
      break;
    }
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
  // Legacy neutral remains global STOP; the two manual streams have
  // separate canonical domain-only neutral frames.
  if(priority_stop)return stop_frame(uint8_t(n));
  if(kind==cd::Kind::DriveNeutral)return drive_neutral_frame();
  if(kind==cd::Kind::CameraNeutral)return camera_neutral_frame();
  if(kind!=cd::Kind::Invalid)f.assign(kind,uint8_t(n),blob,len);
  return f;
}

// Single writer task. Pace ordinary handoffs by byte time so the hardware
// FIFO does not fill with a backlog of old frames. Reserve room for canonical
// STOP; a frame already on the wire cannot be preempted. No socket calls here.
static uint32_t tx_at=0, tx_span=0;
static bool uart_write(const cd::Frame& f,bool urgent,uint32_t now) {
  if(!urgent && uint32_t(now-tx_at)<tx_span)return false;
  const int reserve=urgent?0:int(sizeof(cameraNeutralBytes)-1);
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
  rx_uno.reserve(200);
}

void serial_mux_pump() {
  // UART framing and control intake never perform a socket write. The bounded
  // network worker owns delivery, with no per-reply Serial USB logging.
  for (int i=0; i<128 && Serial2.available(); ++i) {
    char ch = Serial2.read();
    if (ch == '{') {rx_uno = "{";rx_generation=network_transport::generation();}
    else if (rx_uno.length() && rx_uno.length() < 200) rx_uno += ch;
    if (ch == '}' && rx_uno.length() > 1) {
      network_transport::publishFor(rx_generation,rx_uno.c_str(),rx_uno.length());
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
      if(n>0&&size_t(n)<sizeof(status))network_transport::publishStatus(notice.generation,status,size_t(n));
    }
  }
}
