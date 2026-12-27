#pragma once
#include <stdint.h>

// WS2812 retains its last transmitted pixel; the main loop need not resend an
// identical RGB/brightness request. Track validity so reset always renders once.
struct RgbRefreshState {
  bool valid = false;
  uint8_t red = 0, green = 0, blue = 0, brightness = 0;

  bool changed(uint8_t r, uint8_t g, uint8_t b, uint8_t level) {
    if (valid && red == r && green == g && blue == b && brightness == level)
      return false;
    valid = true;
    red = r; green = g; blue = b; brightness = level;
    return true;
  }

  void reset() { valid = false; }
};
