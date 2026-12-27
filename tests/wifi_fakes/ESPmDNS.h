#pragma once
struct Mdns {bool begin(const char*){return true;} void addService(const char*,const char*,int){} void end(){}};
extern Mdns MDNS;
