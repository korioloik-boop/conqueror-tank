#include "../ConquerorCar_Driver_20220311/HeadingAssist.h"
#include "../ConquerorCar_Driver_20220311/ManualDriveRamp.h"
#include <cassert>
#include <cstdio>

static void target(HeadingAssist &h, uint32_t now, int16_t expectedA, int16_t expectedB) {
    int16_t a=0,b=0;
    assert(h.targets(now,a,b));
    assert(a==expectedA && b==expectedB);
}

struct FlagValue {
    bool integer;
    int value;
    template<class T> bool is() const { return integer; }
    template<class T> T as() const { assert(integer); return T(value); }
};

static void explicit_intent() {
    // Execute the same typed field contract as the production adapter.
    assert(HeadingAssist::optInFlag(FlagValue{true,1}));
    assert(!HeadingAssist::optInFlag(FlagValue{true,0}));
    assert(!HeadingAssist::optInFlag(FlagValue{true,2}));
    assert(!HeadingAssist::optInFlag(FlagValue{false,0})); // absent
    assert(!HeadingAssist::optInFlag(FlagValue{false,1})); // not an integer
    HeadingAssist h;
    int16_t a=0,b=0;
    h.request(100,100,false); // even identical raw track targets do NOT opt in
    assert(!h.requested() && !h.targets(10,a,b));
    h.request(100,80,true);
    assert(!h.requested());  // intentional turning remains unassisted
    h.request(100,-100,true);
    assert(!h.requested());
    h.request(0,0,true);
    assert(!h.requested());
    h.request(100,100,true);
    assert(h.requested() && h.sampling());
    target(h,0,100,100);
    h.clear();
    assert(!h.requested() && !h.targets(10,a,b));

    // Actual G parsing and tagged responses are covered on the production
    // AVR ELF in simavr_uno.c and request construction in deck_state.js.
    // Keep this host policy test independent of the legacy ArduinoJson
    // header (whose old type traits conflict with native Windows clang).

}

static void continuous_manual_heading() {
    HeadingAssist h;
    h.request(100,100,true);
    h.sample(true,262,0,0,0); // capture relative reference, no prior gap
    // A normal slow 2 deg/s rotation, sampled every 20 ms, integrates to 2
    // degrees in 1 s. The old per-step 0.05-degree cutoff lost this entirely.
    for (uint32_t t=20;t<=1000;t+=20) h.sample(true,262,t,100,100);
    target(h,1000,100,98);
    h.request(80,80,true);  // same intended direction, new speed
    target(h,1000,80,78);
    h.request(-80,-80,true); // deliberate reversal clears old course
    target(h,1001,-80,-80);
    h.sample(true,262,1020,80,78); // previous direction still applied
    target(h,1020,-80,-80);
    h.sample(true,262,1400,0,0); // fresh reference only after previous ramp
    for (uint32_t t=1420;t<=2400;t+=20) h.sample(true,262,t,-80,-80);
    target(h,2400,-78,-80);  // reverse swaps the slow side

    // A fresh direction request after deliberately unequal track commands
    // cannot retain the previous reference.
    h.request(70,50,false);
    assert(!h.requested());
    h.request(70,70,true);
    h.sample(true,-262,2420,70,50);
    h.sample(true,-262,2440,70,70);
    target(h,2440,70,70);
    for(uint32_t t=2460;t<=3440;t+=20) h.sample(true,-262,t,70,70);
    target(h,3440,68,70);
}

static void bounded_ramp() {
    HeadingAssist h;
    ManualDriveRamp ramp;
    h.request(40,40,true);
    ramp.target(40,40,0);
    h.sample(true,1310,0,0,0);
    // Feed the actual ramp suggested targets during an ordinary command.
    for(uint32_t t=20;t<=1000;t+=20) {
        h.sample(true,1310,t,ramp.applied_a,ramp.applied_b);
        int16_t a,b;
        assert(h.targets(t,a,b));
        assert(a>0 && b>0 && a<=40 && b<=40);
        assert(a-b<=8 && b-a<=8); // trim at most 20% of the request
        const int16_t prevA=ramp.applied_a,prevB=ramp.applied_b;
        ramp.target(a,b,t);
        ramp.tick(t);
        assert(ramp.applied_a-prevA<=ManualDriveRamp::rise);
        assert(ramp.applied_b-prevB<=ManualDriveRamp::rise);
        assert(prevA-ramp.applied_a<=ManualDriveRamp::fall);
        assert(prevB-ramp.applied_b<=ManualDriveRamp::fall);
    }
    target(h,1000,40,32);
    assert(ramp.applied_a==40 && ramp.applied_b==32);
    // Existing immediate STOP cancels both target and reference. No feedback
    // tick can energize either output in the absence of a new manual command.
    ramp.stop();
    h.clear();
    int16_t a,b;
    assert(!h.targets(1020,a,b));
    assert(!ramp.tick(1020) && !ramp.active());
}

static void elapsed_time() {
    HeadingAssist h;
    const uint32_t start=UINT32_MAX-400;
    h.request(120,120,true);
    h.sample(true,262,start,120,120);
    for(uint32_t t=20;t<=1000;t+=20) h.sample(true,262,start+t,120,120);
    target(h,start+1000,120,118);
    // Old cached sample isn't used outside the normal timing window. A
    // subsequent sample alone does not re-engage the cancelled reference.
    target(h,start+1061,120,120);
    assert(h.requested() && !h.sampling());
    h.sample(true,262,start+1080,120,120);
    target(h,start+1080,120,120);
    h.request(120,120,true); // a new explicit operator command
    assert(h.sampling());
    h.sample(true,262,start+1100,120,120);
    target(h,start+1100,120,120);
}

int main() {
    explicit_intent();
    continuous_manual_heading();
    bounded_ramp();
    elapsed_time();
    std::puts("Explicit heading opt-in, relative slow-rate samples, bounded ramp, reversal and STOP passed");
}
