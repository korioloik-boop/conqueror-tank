// Use the pinned ArduinoJson parser and the actual production validator.
#define ARDUINOJSON_USE_DOUBLE 0
#define ARDUINOJSON_USE_LONG_LONG 0
#include <ArduinoJson-v6.11.1.h>
#include "../ConquerorCar_Driver_20220311/ManualWireNumber.h"
#include <cassert>

static int16_t read(JsonVariant field,int16_t lo,int16_t hi) {
  int16_t v=0;
  assert(manual_wire::readBoundedInt(field,lo,hi,v));
  return v;
}
int main() {
  StaticJsonDocument<200> doc;
  for (const char* json : {"{\"N\":122,\"D1\":1.0,\"D2\":-1e0}",
                          "{\"N\":123,\"D1\":1.0,\"D2\":-1.0}"}) {
    assert(!deserializeJson(doc,json));
    assert(read(doc["D1"],-1,1)==1);
    assert(read(doc["D2"],-1,1)==-1);
  }
  assert(!deserializeJson(doc,"{\"D1\":1000,\"D2\":-1000.0}"));
  assert(read(doc["D1"],-1000,1000)==1000);
  assert(read(doc["D2"],-1000,1000)==-1000);
  for (const char* json : {"{\"D1\":0.25}", "{\"D1\":\"1\"}", "{\"D1\":true}", "{\"D1\":null}", "{}", "{\"D1\":1001}"}) {
    assert(!deserializeJson(doc,json));
    int16_t v=7;
    assert(!manual_wire::readBoundedInt(doc["D1"],-1000,1000,v));
    assert(v==7);
  }
}
