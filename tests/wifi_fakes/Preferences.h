#pragma once
#include <cstdio>
#include <fstream>
#include <cstdlib>
extern bool fail_write;
struct Preferences {
  bool begin(const char*,bool){return true;}
  const char* path(){return std::getenv("MOCK_WIFI_NVS");}
  bool isKey(const char*){return bool(std::ifstream(path(),std::ios::binary));}
  size_t getBytesLength(const char*){std::ifstream f(path(),std::ios::binary|std::ios::ate);return f?size_t(f.tellg()):0;}
  size_t getBytes(const char*,void*p,size_t n){std::ifstream f(path(),std::ios::binary);return size_t(f.read(static_cast<char*>(p),n).gcount());}
  size_t putBytes(const char*,const void*p,size_t n){if(fail_write)return 0;std::ofstream f(path(),std::ios::binary|std::ios::trunc);return f.write(static_cast<const char*>(p),n)?n:0;}
  bool remove(const char*){return !fail_write && !std::remove(path());}
};
