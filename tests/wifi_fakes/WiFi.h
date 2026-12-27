#pragma once
#include "Arduino.h"
#define WIFI_OFF 0
#define WIFI_AP 2
#define WL_CONNECTED 3
#define WIFI_SCAN_RUNNING -1
struct MockWiFi {
  std::string sta,ap;
  bool connected=false,scan_done=false,fail_ap=false;
  unsigned starts=0,stops=0,aps=0;
  void persistent(bool){}
  bool mode(int){return true;}
  void setAutoReconnect(bool){}
  bool softAP(const char*n,const char*,int){++aps;ap=n;if(fail_ap){fail_ap=false;return false;}return true;}
  void enableAP(bool){}
  void enableSTA(bool on){if(!on){++stops;connected=false;sta.clear();}}
  void begin(const char*n,const char*){++starts;sta=n;}
  int status(){return connected?WL_CONNECTED:0;}
  int scanNetworks(bool,bool){scan_done=false;return WIFI_SCAN_RUNNING;}
  int scanComplete(){return scan_done?3:WIFI_SCAN_RUNNING;}
  String SSID(int i){return i==2?"another-network":"same-network";}
  void scanDelete(){}
};
extern MockWiFi WiFi;
