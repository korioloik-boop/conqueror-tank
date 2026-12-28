// Host side of the UART link for tests: the ESP32 encoder and decoder with a
// small reader for flat JSON test commands in place of the SDK's cJSON.
#pragma once
#include "../esp32-cam-sta/uno_link.h"
#include <cstdlib>
#include <string>

struct FlatJson {
  std::string s;
  // Position of the value of a member, or npos.
  size_t find(const char* key) const {
    const size_t at = s.find("\"" + std::string(key) + "\":");
    return at == std::string::npos ? at : at + strlen(key) + 3;
  }
  uno_link::Field field(const char* key) const {
    uno_link::Field f;
    const size_t at = find(key);
    if (at == std::string::npos || !s.compare(at, 4, "null")) return f;
    char* end = nullptr;
    f.value = strtod(s.c_str() + at, &end);
    f.present = true;
    f.number = end != s.c_str() + at;
    return f;
  }
  const char* text(const char* key) const {
    static std::string value;
    const size_t at = find(key);
    if (at == std::string::npos || s[at] != '"') return nullptr;
    value = s.substr(at + 1, s.find('"', at + 1) - at - 1);
    return value.c_str();
  }
};
