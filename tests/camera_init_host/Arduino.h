#pragma once
bool psramFound();
struct SerialOutput {
  int messages = 0;
  template <typename... Args> void printf(const char*, Args...) { ++messages; }
};
extern SerialOutput Serial;
