#include "../ConquerorCar_Driver_20220311/LightingState.h"
#include <cassert>
#include <stdint.h>

int main() {
    LightingState light;
    assert(!light.active && !light.expire(0));
    // A finite request keeps its color and does not finish at the boundary.
    light.request(0, 224, 85, 69, UINT32_MAX-25, 50);
    assert(light.active && light.sequence==0 && light.red==224 && light.green==85 && light.blue==69);
    assert(!light.expire(24));      // exactly 50 ticks through rollover
    assert(light.expire(25));
    assert(!light.active && !light.expire(26));
    // Persistent N8 (and legacy N7 with zero duration) replaces a timed request.
    light.request(0, 1, 2, 3, 10, 100);
    light.request(0, 4, 5, 6, 40, 0);
    assert(light.active && light.red==4 && !light.expire(UINT32_MAX));
    // A new finite request replaces the persistent color and gets a new timer.
    light.request(5, 7, 8, 9, 1000, 200);
    assert(light.active && light.sequence==5 && light.blue==9);
    assert(!light.expire(1200) && light.expire(1201));
    // Explicit clear-all cancels rather than producing a late completion.
    light.request(0, 10, 20, 30, 2000, 300);
    light.clear();
    assert(!light.active && !light.expire(99999));
    light.request(0, 0, 0, 0, 77, 0);
    assert(light.active && !light.expire(500));
}
