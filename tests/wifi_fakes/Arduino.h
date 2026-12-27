#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string>
using SemaphoreHandle_t = bool *;
inline SemaphoreHandle_t xSemaphoreCreateMutex(){ static bool yes=true; return &yes; }
inline bool xSemaphoreTake(SemaphoreHandle_t,int){ return true; }
inline void xSemaphoreGive(SemaphoreHandle_t){}
#define pdTRUE true
#define pdMS_TO_TICKS(x) x
#define portMAX_DELAY 1000
#define INPUT_PULLUP 2
#define HIGH 1
#define LOW 0
extern uint32_t clock_ms;
extern bool boot;
inline uint32_t millis(){return clock_ms;}
inline void pinMode(int,int){}
inline void digitalWrite(int,int){}
inline int digitalRead(int){return boot?LOW:HIGH;}
struct Output { void println(const char*){} };
extern Output Serial;
struct String: std::string {
  using std::string::string;
  String(const std::string& value):std::string(value){}
};
