#include "../ConquerorCar_Driver_20220311/HeadingAssist.h"
#include "../ConquerorCar_Driver_20220311/ManualDriveRamp.h"
#include <cassert>
#include <cstdio>

static void target(HeadingAssist &h, uint32_t now, int16_t expectedA, int16_t expectedB) {
    int16_t a=0,b=0;
    assert(h.targets(now,a,b));
    assert(a==expectedA && b==expectedB);
}

static void explicit_intent() {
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

    // The G field is covered by uno_link.cpp (JSON to UART message), by
    // simavr_uno.c on the production AVR ELF and by deck_state.js.
}

static void continuous_manual_heading() {
    HeadingAssist h;
    h.request(100,100,true);
    h.sample(true,262,0,0,0); // capture relative reference, no prior gap
    // A normal slow 2 deg/s rotation, sampled every 20 ms, integrates to 2
    // degrees in 1 s. The old per-step 0.05-degree cutoff lost this entirely.
    for (uint32_t t=20;t<=1000;t+=20) h.sample(true,262,t,100,100);
    target(h,1000,100,83); // 12 PWM for the angle, 5 for its history
    h.request(80,80,true);  // same intended direction, new speed
    target(h,1000,80,63);
    h.request(-80,-80,true); // deliberate reversal clears old course
    target(h,1001,-80,-80);
    h.sample(true,262,1020,80,78); // previous direction still applied
    target(h,1020,-80,-80);
    h.sample(true,262,1400,0,0); // fresh reference only after previous ramp
    for (uint32_t t=1420;t<=2400;t+=20) h.sample(true,262,t,-80,-80);
    target(h,2400,-63,-80);  // reverse swaps the slow side

    // A fresh direction request after deliberately unequal track commands
    // cannot retain the previous reference.
    h.request(70,50,false);
    assert(!h.requested());
    h.request(70,70,true);
    h.sample(true,-262,2420,70,50);
    // The chassis still swings for a moment after the tracks agree again. That
    // rotation is neither the new course nor an error to steer back from.
    for(uint32_t t=2440;t<2620;t+=20) h.sample(true,-5240,t,70,70);
    target(h,2619,70,70);
    h.sample(true,-262,2620,70,70);
    target(h,2620,70,70);
    for(uint32_t t=2640;t<=3620;t+=20) h.sample(true,-262,t,70,70);
    target(h,3620,53,70);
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
        assert(a-b<=12 && b-a<=12); // trim at most 30% of the request
        const int16_t prevA=ramp.applied_a,prevB=ramp.applied_b;
        ramp.target(a,b,t);
        ramp.tick(t);
        assert(ramp.applied_a-prevA<=ManualDriveRamp::rise);
        assert(ramp.applied_b-prevB<=ManualDriveRamp::rise);
        assert(prevA-ramp.applied_a<=ManualDriveRamp::fall);
        assert(prevB-ramp.applied_b<=ManualDriveRamp::fall);
    }
    target(h,1000,40,28);
    assert(ramp.applied_a==40 && ramp.applied_b==28);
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
    target(h,start+1000,120,103);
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

static void remembered_trim() {
    HeadingAssist h;
    h.request(100,100,true);
    h.sample(true,0,0,0,0);
    // Two degrees off for a while, then back on course: the trim that this
    // chassis needs stays, although the angle error is gone.
    h.sample(true,13100,20,100,100);
    for(uint32_t t=40;t<=1020;t+=20) h.sample(true,0,t,100,100);
    h.sample(true,-13100,1040,100,100);
    target(h,1040,100,88);
    // It never grows past the limit, so the opposite error acts at once.
    h.sample(true,13100,1060,100,100);
    for(uint32_t t=1080;t<=60000;t+=20) h.sample(true,0,t,100,100);
    target(h,60000,100,70);
    h.sample(true,-26200,60020,100,100);
    target(h,60020,100,83);
    // A new command after a release starts without it.
    h.clear();
    h.request(100,100,true);
    h.sample(true,0,60040,0,0);
    target(h,60040,100,100);
}

int main() {
    remembered_trim();
    explicit_intent();
    continuous_manual_heading();
    bounded_ramp();
    elapsed_time();
    std::puts("Explicit heading opt-in, relative slow-rate samples, bounded ramp, reversal and STOP passed");
}
