#include <Arduino.h>
#include "config.h"
#include "serial_mux.h"
#include "network_transport.h"
#include "command_dispatch.h"
#include "uno_link.h"
#include "cJSON.h"

// Wire adapter only. Encoding (uno_link.h) and scheduling (command_dispatch.h)
// are separate and host-tested. tx_mux guards everything below it.
namespace cd = command_dispatch;
static SemaphoreHandle_t tx_mux;
static uno_link::Tags tags;
static uno_link::Link uno;
static cd::State dispatcher(uno_link::stopFrame(),uno_link::driveNeutralFrame(),
                            uno_link::cameraNeutralFrame());
static_assert(DEADMAN_MS==cd::LeaseMs,"keep dispatcher lease in sync with config");

struct JsonCommand {
  cJSON* root;
  explicit JsonCommand(const char* blob) : root(cJSON_ParseWithOpts(blob,nullptr,true)) {}
  ~JsonCommand() { cJSON_Delete(root); }
  JsonCommand(const JsonCommand&)=delete;
  JsonCommand& operator=(const JsonCommand&)=delete;
  uno_link::Field field(const char* key) const {
    const cJSON* x=cJSON_GetObjectItemCaseSensitive(root,key);
    uno_link::Field f;
    f.present=x&&!cJSON_IsNull(x);f.number=cJSON_IsNumber(x);
    if(f.number)f.value=x->valuedouble;
    return f;
  }
  const char* text(const char* key) const {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root,key));
  }
};

// Single writer task. Pace ordinary handoffs by byte time so the hardware
// FIFO does not fill with a backlog of old frames. Reserve room for canonical
// STOP; a frame already on the wire cannot be preempted. No socket calls here.
static uint32_t tx_at=0, tx_span=0;
static bool uart_write(const cd::Frame& f,bool urgent,uint32_t now) {
  if(!urgent && uint32_t(now-tx_at)<tx_span)return false;
  const int reserve=urgent?0:int(uart_frame::MaxWire);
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
      bool wrote=false;
      dispatcher.tick(now,[&](const cd::Frame& f,bool urgent){
        wrote=uart_write(f,urgent,now);
        if(wrote)uno_link::sent(f,tags);
        return wrote;
      });
      // The firmware check only uses ticks without any other traffic.
      cd::Frame probe;
      if(!wrote&&!dispatcher.metrics().pending&&uno.probe(now,probe)&&uart_write(probe,false,now))uno.probed(now);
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
  cd::Frame frame;
  const bool heartbeat=blob&&!strcmp(blob,"{Heartbeat}");
  const size_t len=blob?strlen(blob):0;
  const JsonCommand doc(!heartbeat&&len&&len<=cd::MaxPayload?blob:"");
  if(!tx_mux||xSemaphoreTake(tx_mux,portMAX_DELAY)!=pdTRUE)
    return {cd::Status::Busy,0,0,0};
  if(heartbeat)frame.kind=cd::Kind::Connectivity;
  else if(cJSON_IsObject(doc.root))
    frame=uno_link::command(doc,tags,uno.peer()==uno_link::Peer::Matched);
  auto result=dispatcher.submit(frame,source,millis(),uno.incompatible());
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
}

const char* serial_mux_uno_firmware() {
  if(!tx_mux||xSemaphoreTake(tx_mux,portMAX_DELAY)!=pdTRUE)return "unknown";
  const auto peer=uno.peer();xSemaphoreGive(tx_mux);return uno_link::name(peer);
}

// Tells every newly admitted cockpit, and the current one on a change,
// whether the UNO firmware matches. The result of the first check is awaited.
static void publish_uno_firmware(uno_link::Peer peer) {
  static uint32_t told_generation=0;
  static uno_link::Peer told=uno_link::Peer::Unknown;
  const uint32_t generation=network_transport::generation();
  if(!generation||peer==uno_link::Peer::Unknown||(generation==told_generation&&peer==told))return;
  char status[40];
  const int n=snprintf(status,sizeof(status),"{\"uno_firmware\":\"%s\"}",uno_link::name(peer));
  network_transport::publishStatus(generation,status,size_t(n));
  told_generation=generation;told=peer;
}

void serial_mux_pump() {
  // UART framing and control intake never perform a socket write. The bounded
  // network worker owns delivery, with no per-reply Serial USB logging.
  // A reply belongs to the session that was active at its first byte.
  static uint32_t rx_generation=0;
  static bool rx_partial=false;
  auto peer=uno_link::Peer::Unknown;
  for(int i=0;i<128;++i) {
    const int c=Serial2.available()?Serial2.read():-1;
    if(c<0&&i)break;
    if(xSemaphoreTake(tx_mux,portMAX_DELAY)!=pdTRUE)return;
    char text[cd::MaxPayload+16];
    size_t n=0;
    if(c>=0) {
      if(!rx_partial)rx_generation=network_transport::generation();
      rx_partial=c!=0;
      n=uno.feed(uint8_t(c),millis(),tags,text,sizeof(text));
      dispatcher.confirmed(uno.takeConfirmed());
    }
    peer=uno.peer();
    xSemaphoreGive(tx_mux);
    if(n)network_transport::publishFor(rx_generation,text,n);
    if(c<0)break;
  }
  publish_uno_firmware(peer);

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
