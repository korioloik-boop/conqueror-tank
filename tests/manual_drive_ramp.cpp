#include "../ConquerorCar_Driver_20220311/ManualDriveRamp.h"
#include "../ConquerorCar_Driver_20220311/RemoteLease.h"
#include <cassert>
#include <cstdlib>

int main() {
  // Start, independent targets, periodic steps, and repeated command input.
  ManualDriveRamp r;
  r.target(255, 96, 100);
  assert(!r.tick(119));
  assert(r.tick(120) && r.applied_a == 8 && r.applied_b == 8);
  for (uint32_t t=140; t<=740; t+=20) {
    const int a=r.applied_a, b=r.applied_b;
    r.target(255,96,t); // same target repeated frequently, no reset
    r.tick(t);
    assert(r.applied_a >= a && r.applied_a-a <= ManualDriveRamp::rise);
    assert(r.applied_b >= b && r.applied_b-b <= ManualDriveRamp::rise);
  }
  assert(r.applied_a==255 && r.applied_b==96);
  r.target(117,0,741);
  assert(r.tick(760) && r.applied_a==243 && r.applied_b==84);
  // Late loop: no catch-up leap, no overshoot at the new target.
  assert(r.tick(1200) && r.applied_a==231 && r.applied_b==72);
  for(uint32_t t=1220;t<1500;t+=20) r.tick(t);
  assert(r.applied_a==117 && r.applied_b==0);
  // Reversal must ramp to an actual zero update before energizing opposite.
  r.target(-70,-50,1500);
  bool zero=false;
  for(uint32_t t=1500;t<=2020;t+=20) {
    int a=r.applied_a;
    r.tick(t);
    assert(std::abs(a-r.applied_a)<=ManualDriveRamp::fall);
    if (!r.applied_a) zero=true;
    if (r.applied_a<0) assert(zero);
  }
  assert(r.applied_a==-70 && r.applied_b==-50);
  // A full STOP cancels both desired and applied output in the same call.
  r.target(0,0,2040);
  assert(!r.active() && !r.applied_a && !r.applied_b && !r.tick(100000));
  // A fresh direction request after stop waits for a new period.
  r.target(100,100,100001);
  assert(!r.tick(100020) && r.tick(100021));
  r.stop();
  assert(!r.tick(200000));
  // Keepalive alone must not restart a stopped drive.
  RemoteLease lease;
  lease.arm(200000);
  r.target(20,30,200000);
  r.tick(200020);
  if (lease.expired(201800)) { lease.clear(); r.stop(); }
  assert(!r.active() && !lease.refresh(201900) && !r.tick(201900));
  // Clock rollover must preserve the period, never turn a small interval into
  // a huge catch-up jump.
  r.target(-255,1,UINT32_MAX-10);
  assert(!r.tick(4));
  assert(r.tick(9) && r.applied_a==-8 && r.applied_b==1);
  // Rapid retargeting while decelerating must not jump across zero or overshoot.
  r.target(255,-1,10);
  r.tick(29);
  assert(r.applied_a==0 && r.applied_b==0);
  r.target(-255,0,30);
  r.tick(49);
  assert(r.applied_a==-8 && r.applied_b==0);
}
