// Compile the real production serial_mux.cpp with explicit host test doubles
// and real upstream cJSON. No networking, physical UART or motors connected.
#include "Arduino.h"
#include "WiFi.h"
#include "serial_mux.h"
#include "config.h"
#include <cJSON.h>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <random>

static std::unordered_map<void*,size_t> live;
static size_t live_bytes=0,peak_bytes=0,allocs=0,frees=0;
static int fail_after=-1;
static bool allocation_failed=false;
static void *tracked_malloc(size_t n){
    if(fail_after==0){allocation_failed=true;return nullptr;}
    if(fail_after>0)--fail_after;
    void *p=std::malloc(n);
    if(p){assert(!live.count(p));live[p]=n;live_bytes+=n;peak_bytes=std::max(peak_bytes,live_bytes);++allocs;}
    return p;
}
static void tracked_free(void *p){
    if(!p)return;
    auto it=live.find(p);assert(it!=live.end());live_bytes-=it->second;live.erase(it);++frees;std::free(p);
}
static unsigned checks=0,xfails=0;
static std::vector<std::string> broadcast;
void ws_broadcast(const char *json,size_t len){broadcast.emplace_back(json,len);}
#define C(x) do { if(!(x)){std::cerr<<"FAIL line "<<__LINE__<<": "<<#x<<"\n";std::abort();}++checks; } while(0)
static const std::string STOP="{\"N\":100}";
static const char move[]="{\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}";
static bool input(const char *msg,int who=1){
    bool res=serial_mux_client_input(msg,who);
    C(live.empty()&&live_bytes==0); C(!mock::mutex_held);
    return res;
}
static void tx_empty(){C(Serial2.tx.empty());}
static void reset(){
    mock::mutex_available=true;Serial2.capacity=1024;Serial2.partial=-1;
    C(input(STOP.c_str()));Serial2.tx.clear();
}
static void lease(){
    reset();mock::now=100;
    C(input(move));C(Serial2.tx.back()==move);Serial2.tx.clear();
    C(!input(move,2));C(!input("{\"N\":121}",2));tx_empty();
    mock::now+=1000;C(input("{\"N\":121}",1));Serial2.tx.clear();
    C(input("{\"N\":21,\"D1\":2}",2));Serial2.tx.clear();
    mock::now+=DEADMAN_MS;
    serial_mux_pump();C(Serial2.tx.back()==STOP);Serial2.tx.clear();
    C(!input("{\"N\":121}",1));tx_empty();
    C(input(move,2));Serial2.tx.clear();C(input(STOP.c_str(),1));C(Serial2.tx.back()==STOP);
}
static void bad_frames(){
    reset();
    const char *bad[]={
     "", "{", "[1,2]", "{\"N\":true}", "{\"N\":\"120\"}", "{\"N\":1.5}", "{\"N\":0}", "{\"N\":122}",
     "{\"N\":120,\"D1\":180,\"D2\":1}", "{\"N\":120,\"D1\":180,\"D2\":1,\"D3\":\"120\",\"D4\":1}",
     "{\"N\":120,\"D1\":-1,\"D2\":1,\"D3\":180,\"D4\":1}",
     "{\"N\":120,\"D1\":256,\"D2\":1,\"D3\":180,\"D4\":1}",
     "{\"N\":120,\"D1\":180,\"D2\":3,\"D3\":180,\"D4\":1}",
     "{\"N\":120,\"D1\":180.5,\"D2\":1,\"D3\":180,\"D4\":1}",
     "{\"N\":120,\"D1\":true,\"D2\":1,\"D3\":180,\"D4\":1}",
     "{\"N\":101,\"D1\":4}", "{\"N\":102,\"D1\":0}", "{\"N\":102,\"D1\":10}",
     "{\"N\":100}garbage", "{\"outer\":{\"N\":120}}"
    };
    for(auto s:bad){C(!input(s));tx_empty();}
    std::string empty="{\"H\":\"\",\"N\":21,\"D1\":2}";
    std::string exact="{\"H\":\""+std::string(95-empty.size(),'x')+"\",\"N\":21,\"D1\":2}";
    C(exact.size()==95);C(input(exact.c_str()));C(Serial2.tx.back()==exact);Serial2.tx.clear();
    exact.insert(6,"x");C(exact.size()==96);C(!input(exact.c_str()));tx_empty();
    // cJSON GetObjectItem finds the first duplicate while ArduinoJson can
    // use a later value. Explicit known contract gap, not silently blessed.
    const char duplicate[]="{\"N\":120,\"D1\":180,\"D1\":999,\"D2\":1,\"D3\":180,\"D4\":1}";
    if(input(duplicate)){++xfails;std::cout<<"XFAIL duplicate D1 accepted at bridge\n";reset();}
    else {std::cerr<<"XPASS duplicate keys rejected (review contract)\n";std::abort();}
}
static void failures(){
    reset();Serial2.capacity=0;
    C(!input(move));tx_empty();
    C(input(STOP.c_str()));tx_empty();C(!input(move));tx_empty();
    Serial2.capacity=1024;serial_mux_pump();C(Serial2.tx.back()==STOP);
    Serial2.tx.clear();C(input(move));Serial2.tx.clear();
    Serial2.capacity=0;C(input(STOP.c_str()));tx_empty();
    C(!input(move,2));Serial2.capacity=1024;serial_mux_pump();C(Serial2.tx.back()==STOP);
    reset();Serial2.partial=2;C(!input(move));C(Serial2.tx.back()=="{\"");Serial2.partial=-1;reset();
    mock::mutex_available=false;C(!input(move));tx_empty();mock::mutex_available=true;
    C(input(move));mock::mutex_available=false;serial_mux_client_closed(1);mock::mutex_available=true;
    mock::now+=DEADMAN_MS;serial_mux_pump();C(Serial2.tx.back()==STOP);reset();
    // Fail each successive cJSON allocation. Every partial parse must free
    // previously allocated nodes/strings and must not forward a move.
    for(int i=0;i<32;++i){
        fail_after=i;allocation_failed=false;Serial2.tx.clear();
        bool result=input(move);
        fail_after=-1;
        if(allocation_failed){C(!result);tx_empty();}
        else {C(result);C(Serial2.tx.back()==move);}
        reset();
    }
}
static void tcp_faults(){
    reset();
    auto lan=std::make_shared<mock::Client>();lan->ip=IPAddress(10,0,0,9);mock::pending.push_back(lan);
    serial_mux_pump();C(!lan->open);tx_empty();
    auto app=std::make_shared<mock::Client>();mock::pending.push_back(app);
    serial_mux_pump();app->feed("{\"N\":120,\"D1\":180,");serial_mux_pump();tx_empty();
    app->feed("\"D2\":1,\"D3\":180,\"D4\":1}");serial_mux_pump();C(Serial2.tx.back()==move);Serial2.tx.clear();
    app->feed("{Heartbeat}");serial_mux_pump();C(Serial2.tx.back()=="{\"N\":121}");Serial2.tx.clear();
    app->feed("{\"N\":120,");serial_mux_pump();tx_empty();
    app->feed("{\"N\":21,\"D1\":2}");serial_mux_pump();C(Serial2.tx.back()=="{\"N\":21,\"D1\":2}");Serial2.tx.clear();
    // A reply from the real serial reassembler is emitted once at completion.
    broadcast.clear();for(char c:std::string("{d_"))Serial2.rx.push_back(c);
    serial_mux_pump();C(broadcast.empty());
    for(char c:std::string("150}"))Serial2.rx.push_back(c);
    serial_mux_pump();C(broadcast.size()==1&&broadcast.back()=="{d_150}");C(app->tx.back()=="{d_150}");
    // Abrupt loss of the active TCP client.
    app->open=false;serial_mux_pump();C(Serial2.tx.back()==STOP);
    reset();
}
static void heap_stress(){
    reset();std::mt19937 rng(0x5812fe9);
    for(unsigned i=0;i<10000;++i){
        std::string msg;
        switch(i%4){
        case 0: msg="{\"H\":\""+std::string(1+rng()%70,'a')+"\",\"N\":21,\"D1\":2}";break;
        case 1: msg="{\"N\":120,\"D1\":100}";break;
        case 2: msg="{\"x\": [1,2,"+std::string(rng()%80,'x');break;
        default:msg=std::string(1+rng()%140,'!');break;
        }
        fail_after=(i%7==0)?int(rng()%10):-1;allocation_failed=false;
        input(msg.c_str());fail_after=-1;
        Serial2.tx.clear();
    }
    C(live.empty()&&allocs==frees);
    std::cout<<"cJSON tracked calls allocations="<<allocs<<" frees="<<frees<<" live="<<live_bytes<<" peak="<<peak_bytes<<" host bytes\n";
}
int main(){
    cJSON_Hooks hooks={tracked_malloc,tracked_free};cJSON_InitHooks(&hooks);
    serial_mux_init();serial_mux_pump();C(Serial2.tx.back()==STOP);Serial2.tx.clear();
    lease();bad_frames();failures();tcp_faults();heap_stress();C(mock::restart_count==0);
    cJSON_InitHooks(nullptr);
    std::cout<<"ESP serial_mux host checks="<<checks<<" xfails="<<xfails<<" PASS\n";
}
