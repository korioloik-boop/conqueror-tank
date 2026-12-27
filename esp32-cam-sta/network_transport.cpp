#include "network_transport.h"
#include <Arduino.h>
#include <WiFi.h>
#include "lwip/sockets.h"
#include <errno.h>
#include "config.h"
#include "httpd_servers.h"
#include "serial_mux.h"
#include "operator_session.h"

namespace network_transport {
namespace {
struct Clock { uint32_t operator()()const{return millis();} };
struct Lock {
  portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
  void lock(){portENTER_CRITICAL(&mux);}
  void unlock(){portEXIT_CRITICAL(&mux);}
};
Clock clock_;
Lock lock_;
network_outbox::State<Clock,Lock> outbox(clock_,lock_);

// The network worker exclusively owns the legacy hotspot TCP socket. This
// optional compatibility transport remains mutually exclusive with the WS.
NetworkServer tcp(IPAddress(192,168,4,1),TCP_CMD_PORT);
NetworkClient client;
uint32_t legacyToken=0,hbAt=0;
bool hbAnswered=true;
uint8_t hbMissed=0;
char rx[201]={};
size_t rxLen=0;
void releaseLegacy(){
  if(!legacyToken)return;
  const auto token=legacyToken;legacyToken=0;
  closed(token);
  client.stop();
  serial_mux_client_closed(operator_session::Legacy);
  operator_legacy_release(token);
  rxLen=0;
}
void acceptLegacy(){
  if(legacyToken&&!client.connected())releaseLegacy();
  NetworkClient nc=tcp.accept();
  if(!nc)return;
  IPAddress rip=nc.remoteIP();
  if(legacyToken||rip[0]!=192||rip[1]!=168||rip[2]!=4){nc.stop();return;}
  const auto token=operator_legacy_claim();
  if(!token){nc.stop();return;}
  if(!serial_mux_client_opened(operator_session::Legacy,0)){operator_legacy_release(token);nc.stop();return;}
  client=nc;legacyToken=token;rxLen=0;hbAt=millis();hbAnswered=true;hbMissed=0;
  opened(token,Channel::legacy);
}
void legacyInput(){
  for(unsigned i=0;i<128&&legacyToken&&client.available();++i){
    const int c=client.read();if(c<0)break;
    if(c=='{'){rx[0]='{';rxLen=1;}
    else if(c!=' '&&rxLen&&rxLen<sizeof(rx)-1)rx[rxLen++]=char(c);
    if(c=='}'&&rxLen>1){
      rx[rxLen]=0;
      recordRx(legacyToken);
      if(!strcmp(rx,"{Heartbeat}")){
        hbAnswered=true;hbMissed=0;
        serial_mux_client_input("{\"N\":121}",operator_session::Legacy);
      }else{
        const auto result=serial_mux_client_input(rx,operator_session::Legacy);
        recordCommand(legacyToken,result.accepted());
      }
      rxLen=0;
    }
  }
}
void legacyOutput(){
  if(!legacyToken)return;
  const uint32_t now=millis();
  if(!client.connected()||WiFi.softAPgetStationNum()==0){releaseLegacy();return;}
  if(uint32_t(now-hbAt)>=1000){
    // Retain original app heartbeat semantics, but never block on a write.
    constexpr char heartbeat[]="{Heartbeat}";
    if(sendOnce(client.fd(),heartbeat,sizeof(heartbeat)-1)!=Outcome::sent){releaseLegacy();return;}
    hbAt=now;
    if(hbAnswered)hbAnswered=false;
    else if(++hbMissed>3){releaseLegacy();return;}
  }
  Message m;
  if(!outbox.takeLegacy(legacyToken,m))return;
  const auto result=sendOnce(client.fd(),m.bytes,m.length);
  completed(result);
  // A zero-byte would-block can drop ordinary telemetry. A partial write
  // cannot be followed by a new brace message, so close the transport.
  if(result==Outcome::failed)releaseLegacy();
}
void worker(void*){
  tcp.begin();tcp.setNoDelay(true);
  uint32_t stackAt=millis();
  for(;;){
    acceptLegacy();
    if(legacyToken){legacyInput();legacyOutput();}
    // Post at most one WS job from this independent task; if HTTPD's control
    // socket is busy it cannot stall the UART loop or the WS intake task.
    ws_network_pump();
    const uint32_t now=millis();
    if(uint32_t(now-stackAt)>=5000){stackAt=now;outbox.workerStack(uxTaskGetStackHighWaterMark(nullptr));}
    vTaskDelay(pdMS_TO_TICKS(5)?pdMS_TO_TICKS(5):1);
  }
}
}
void start(){
  if(xTaskCreate(worker,"net-out",4096,nullptr,2,nullptr)!=pdPASS)ESP.restart();
}
void opened(uint32_t t,Channel c){outbox.open(t,c);}
void closed(uint32_t t){outbox.close(t);}
uint32_t generation(){return outbox.generation();}
void publish(const char* bytes,size_t len){outbox.publish(bytes,len);}
void publishFor(uint32_t t,const char* bytes,size_t len){outbox.publishFor(t,bytes,len);}
bool publishStatus(uint32_t t,const char* bytes,size_t len){return outbox.publishStatus(t,bytes,len);}
void recordRx(uint32_t t){outbox.received(t);}
void recordCommand(uint32_t t,bool accepted){outbox.command(t,accepted);}
Snapshot snapshot(){return outbox.snapshot();}
uint32_t webCloseRequested(){return outbox.closeRequested();}
uint32_t reserveWebJob(){return outbox.reserveWebJob();}
void postingFailed(uint32_t t){outbox.postingFailed(t);}
bool takeWeb(uint32_t t,Message& m){return outbox.takeWeb(t,m);}
void finishWebJob(uint32_t t){outbox.finishWebJob(t);}
void completed(Outcome o){outbox.completed(o);}
Outcome sendOnce(int fd,const void* bytes,size_t len,int flags){
  if(fd<0||!bytes||!len)return Outcome::failed;
  const int n=send(fd,bytes,len,flags|MSG_DONTWAIT);
  if(n==int(len))return Outcome::sent;
  if(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK))return Outcome::would_block;
  // Includes zero, partial write and fatal socket error: caller closes once.
  return Outcome::failed;
}
}
