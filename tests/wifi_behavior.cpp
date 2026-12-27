// Compile the actual net.cpp against deterministic Wi-Fi, Preferences, and time.
// Each invocation represents a fresh power cycle; only the fake NVS file survives.
#include "net.h"
#include "wifi_form.h"
#include "WiFi.h"
#include "ESPmDNS.h"
#include <cassert>
#include <cstring>
#include <cstdlib>
uint32_t clock_ms=1000;
bool boot=false, fail_write=false;
MockWiFi WiFi; Output Serial; Mdns MDNS;
static void tick(uint32_t delta){clock_ms+=delta;net_pump();}
static SetupStatus status(){SetupStatus s{};net_get_status(s);return s;}
using wifi_setup::Edit; using wifi_setup::State;
int main(int argc,char **argv){
  assert(argc==2);
  std::string test=argv[1];
  const char *key=std::getenv("WIFI_TEST_KEY"); assert(key!=nullptr);
  assert(net_init());tick(100);
  if(test=="form"){
    wifi_setup::Form f{};
    auto form=[&](const std::string& s){return wifi_setup::parse(s.data(),s.size(),f);};
    assert(form("op=station&name=a%26b%2Bc+d&key="));assert(!strcmp(f.name,"a&b+c d"));
    assert(!form("op=station&name=%00&key="));assert(!form("op=station&name=%QG&key="));
    assert(!form("op=station&op=reset&name=a&key="));assert(!form("op=scan&name=&key=&"));
    assert(!form("op=scan&name=&key=&bad=1"));assert(!form("op=scan&key="));
    assert(!form("op=hotspot&name="+std::string(33,'x')+"&key="));
    assert(wifi_setup::observe(true,false,0xfffffff0u,5)==State::connecting);
    assert(wifi_setup::observe(true,false,0xfffffff0u,30000)==State::failed);
  }else if(test=="save"){
    assert(status().state==State::ap_only);assert(WiFi.ap=="bootstrap");
    assert(net_submit(Edit::hotspot,"changed",key)==SetupResult::ok);
    assert(status().pending);assert(net_submit(Edit::ap_only,nullptr,nullptr)==SetupResult::busy);
    tick(500);assert(WiFi.ap=="bootstrap");tick(501);assert(WiFi.ap=="changed");
    assert(net_submit(Edit::station,"hidden-router",key)==SetupResult::ok);
    tick(1000);assert(WiFi.sta=="hidden-router");assert(status().state==State::connecting);
  }else if(test=="reboot"){
    assert(WiFi.ap=="changed");assert(WiFi.sta=="hidden-router");
    tick(21000);assert(status().state==State::failed);assert(WiFi.ap=="changed");
    assert(net_request_scan());tick(101);assert(status().scanning);
    WiFi.scan_done=true;tick(101);assert(status().count==2);assert(!status().scanning);
    tick(70000);assert(WiFi.starts==2);WiFi.connected=true;tick(150);assert(sta_connected());
    assert(status().state==State::connected);WiFi.connected=false;tick(150);
    assert(status().state==State::connecting);assert(WiFi.ap=="changed");
    fail_write=true;assert(net_submit(Edit::ap_only,nullptr,nullptr)==SetupResult::storage_error);
    assert(!status().pending);assert(status().storage_error);fail_write=false;
    assert(net_submit(Edit::hotspot,"open","")==SetupResult::invalid);
    assert(net_submit(Edit::ap_only,nullptr,nullptr)==SetupResult::ok);tick(1001);
    assert(status().state==State::ap_only);assert(WiFi.ap=="changed");
  }else if(test=="clear"){
    assert(WiFi.ap=="changed" && status().state==State::ap_only);
    boot=true;tick(100);tick(4500);assert(WiFi.ap=="changed");
    tick(510);assert(WiFi.ap=="bootstrap"); assert(status().state==State::ap_only);
  }else if(test=="default"){
    assert(WiFi.ap=="bootstrap" && status().state==State::ap_only && WiFi.starts==0);
  }else if(test=="webreset"){
    assert(net_submit(Edit::hotspot,"changed",key)==SetupResult::ok);tick(1001);
    assert(net_submit(Edit::reset,nullptr,nullptr)==SetupResult::ok);tick(1001);
    assert(WiFi.ap=="bootstrap" && status().state==State::ap_only);
  }else assert(false);
}
