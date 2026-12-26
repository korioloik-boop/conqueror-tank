#pragma once
// Minimal deterministic adapter for host-compiling production serial_mux.cpp.
// It is not Arduino, FreeRTOS, Wi-Fi or ESP32 hardware simulation.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#include <algorithm>
namespace mock {
inline uint32_t now=0;
inline bool mutex_available=true;
inline bool mutex_held=false;
inline unsigned restart_count=0;
}
inline uint32_t millis(){return mock::now;}
using SemaphoreHandle_t=int*;
inline SemaphoreHandle_t xSemaphoreCreateMutex(){static int m;return &m;}
inline constexpr int pdTRUE=1;
inline unsigned pdMS_TO_TICKS(unsigned v){return v;}
inline int xSemaphoreTake(SemaphoreHandle_t,unsigned){
    if(!mock::mutex_available || mock::mutex_held)return 0;
    mock::mutex_held=true;return pdTRUE;
}
inline void xSemaphoreGive(SemaphoreHandle_t){mock::mutex_held=false;}
inline constexpr int SERIAL_8N1=0;
class String{
    std::string s;
public:
    String()=default;
    String(const char *v):s(v){}
    size_t length()const{return s.size();}
    void reserve(size_t n){s.reserve(n);}
    String& operator=(const char *v){s=v;return *this;}
    String& operator+=(char c){s+=c;return *this;}
    bool operator==(const char *v)const{return s==v;}
    const char *c_str()const{return s.c_str();}
};
struct MockSerial {
    std::vector<std::string> tx;
    std::deque<unsigned char> rx;
    int capacity=1024;
    int partial=-1;
    void begin(unsigned,int=0,int=0,int=0){}
    int availableForWrite()const{return capacity;}
    size_t write(const uint8_t *p,size_t n){
        if(partial>=0)n=std::min(n,size_t(partial));
        tx.emplace_back(reinterpret_cast<const char*>(p),n);
        return n;
    }
    int available()const{return int(rx.size());}
    int read(){int r=rx.front();rx.pop_front();return r;}
    void print(const String&){}
    void println(const char*){}
};
inline MockSerial Serial,Serial2;
struct MockESP{void restart(){++mock::restart_count;}};
inline MockESP ESP;
