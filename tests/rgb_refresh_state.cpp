#include "../ConquerorCar_Driver_20220311/RgbRefreshState.h"
#include <cassert>

int main() {
    RgbRefreshState pixel;
    // Reset must transmit a real first frame, even when the desired LED is off.
    assert(pixel.changed(0,0,0,20));
    for(int i=0;i<1000;++i) assert(!pixel.changed(0,0,0,20));

    // Standby breathing: repeated loop iterations do not transmit. Each
    // actual brightness step still transmits, including a change back down.
    assert(pixel.changed(238,130,238,1));
    assert(!pixel.changed(238,130,238,1));
    assert(pixel.changed(238,130,238,2));
    assert(!pixel.changed(238,130,238,2));
    assert(pixel.changed(238,130,238,1));

    // Low-voltage red/black phase changes remain observable; within a phase
    // redundant writes are skipped. Return to the earlier color sends again.
    assert(pixel.changed(255,0,0,20));
    assert(!pixel.changed(255,0,0,20));
    assert(pixel.changed(0,0,0,20));
    assert(!pixel.changed(0,0,0,20));
    assert(pixel.changed(255,0,0,20));

    // Persistent RGB request, brightness change, timed end / explicit clear.
    assert(pixel.changed(50,60,70,20));
    for(int i=0;i<1000;++i) assert(!pixel.changed(50,60,70,20));
    assert(pixel.changed(50,60,70,25));
    assert(pixel.changed(50,60,71,25));
    assert(!pixel.changed(50,60,71,25));
    assert(pixel.changed(0,0,0,25));
    assert(!pixel.changed(0,0,0,25));
    pixel.reset();
    assert(pixel.changed(0,0,0,25));
}
