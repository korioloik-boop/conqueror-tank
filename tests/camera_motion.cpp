#include "../ConquerorCar_Driver_20220311/CameraMotion.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <initializer_list>

using namespace camera_motion;

static void tick(PanTilt& m, uint32_t now) {
    // Check the actual per-tick displacement, the fixed-point acceleration
    // and both angle/pulse limits for every sample.
    const int16_t p = m.pan.position, t = m.tilt.position;
    const int8_t pv = m.pan.velocity, tv = m.tilt.velocity;
    assert(m.update(now));
    assert(m.pan.position - p == m.pan.velocity);
    assert(m.tilt.position - t == m.tilt.velocity);
    assert(abs(m.pan.velocity) <= Speed && abs(m.tilt.velocity) <= Speed);
    assert(abs(m.pan.velocity - pv) <= Accel && abs(m.tilt.velocity - tv) <= Accel);
    assert(m.pan.position >= PanMin*Scale && m.pan.position <= PanMax*Scale);
    assert(m.tilt.position >= TiltMin*Scale && m.tilt.position <= TiltMax*Scale);
    const uint16_t minUs = 544, maxUs = 2400;
    for (Axis* a : {&m.pan, &m.tilt}) {
        assert(a->pulse(minUs,maxUs) >= minUs && a->pulse(minUs,maxUs) <= maxUs);
    }
}

static void settle(PanTilt& m, uint32_t& now) {
    // A held or released absolute target is stationary after settling;
    // under normal timing a full move takes less than 10 seconds.
    for (int i = 0; i < 500; ++i) {
        now += PeriodMs;
        tick(m, now);
    }
    assert(m.pan.position == m.pan.target*Scale && m.pan.velocity == 0);
    assert(m.tilt.position == m.tilt.target*Scale && m.tilt.velocity == 0);
}

int main() {
    PanTilt m;
    uint32_t now = UINT32_MAX-10;
    m.begin(90, now);
    m.set(1, PanMax);
    m.set(2, TiltMin);
    const int16_t p = m.pan.position, t = m.tilt.position;
    assert(!m.update(now+19));
    assert(m.pan.position == p && m.tilt.position == t);
    now += PeriodMs; // rollover; exactly one update, both axes move
    tick(m, now);
    assert(m.pan.position > p && m.tilt.position < t);
    assert(m.pan.pulse(544,2400) > 1472 && m.tilt.pulse(544,2400) < 1472);
    // Missed updates must never cause a big angle jump or catch-up loop.
    now += 1000;
    tick(m, now);
    assert(!m.update(now));
    settle(m, now);
    assert(m.pan.target == PanMax && m.tilt.target == TiltMin);
    // Both axes' full-speed cruise advances exactly 45 degrees per second.
    // The integer scale also retains the original acceleration of 400 deg/s^2.
    static_assert(int32_t(Speed)*1000 == int32_t(45)*Scale*PeriodMs, "exact 45 deg/s");
    static_assert(int32_t(Accel)*1000000 == int32_t(400)*Scale*PeriodMs*PeriodMs,
                  "400 deg/s^2");
    m.begin(90, now);
    m.set(1, PanMax);
    m.set(2, TiltMin);
    for (int i=0; i<10; ++i) {
        now += PeriodMs;
        tick(m, now);
    }
    assert(m.pan.velocity == Speed && m.tilt.velocity == -Speed);
    const int16_t panCruise = m.pan.position, tiltCruise = m.tilt.position;
    for (int i=0; i<1000/PeriodMs; ++i) {
        now += PeriodMs;
        tick(m, now);
        assert(m.pan.velocity == Speed && m.tilt.velocity == -Speed);
    }
    assert(m.pan.position - panCruise == 45*Scale);
    assert(tiltCruise - m.tilt.position == 45*Scale);
    settle(m, now);
    m.set(3, INT16_MAX);
    assert(m.pan.target == PanMax && m.tilt.target == TiltMax);
    m.set(3, INT16_MIN);
    assert(m.pan.target == PanMin && m.tilt.target == TiltMin);
    m.set(0, 90); m.set(4, 90);
    assert(m.pan.target == PanMin && m.tilt.target == TiltMin);
    m.nudge(3); m.nudge(2);
    assert(m.pan.target == PanMin+10 && m.tilt.target == TiltMin+10);
    m.nudge(5);
    assert(m.pan.target == 90 && m.tilt.target == 90);
    settle(m,now);
    // Retarget both axes with arbitrary history (including near endpoints,
    // a reversal at full speed, and changes before arriving at an old target).
    uint32_t rng = 0x12345678;
    for (int i = 0; i < 20000; ++i) {
        rng = rng * 1664525u + 1013904223u;
        if (!(rng & 3u)) m.set(1, int16_t((rng >> 16) % 241)-30);
        if (!(rng & 7u)) m.set(2, int16_t((rng >> 8) % 241)-30);
        now += PeriodMs;
        tick(m, now);
    }
    settle(m, now);
    // Repeat some long and short moves to check no overshoot of a stable target.
    for (int a=PanMin; a<=PanMax; a+=3) {
        m.set(1,a);
        const int16_t old=m.pan.position;
        for (int i=0;i<300;++i) {
            now += PeriodMs;
            tick(m, now);
            if (old<=a*Scale) assert(m.pan.position<=a*Scale);
            else assert(m.pan.position>=a*Scale);
        }
        assert(m.pan.position==a*Scale && m.pan.velocity==0);
    }
}
