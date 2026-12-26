#include "../ConquerorCar_Driver_20220311/RemoteLease.h"
#include "../esp32-cam-sta/pilot_lease.h"
#include <cassert>
#include <stdint.h>
int main() {
    RemoteLease motor;
    assert(!motor.refresh(10));
    motor.arm(10); assert(motor.active);
    assert(motor.refresh(1000)); assert(!motor.expired(2700));
    assert(motor.expired(2800)); assert(!motor.refresh(2800));
    motor.clear(); assert(!motor.refresh(3000));
    motor.arm(UINT32_MAX-100); assert(!motor.expired(100)); assert(motor.expired(1800));
    PilotLease pilot;
    assert(pilot.acquire(4,100)); assert(!pilot.acquire(5,200));
    assert(!pilot.refresh(5,300,1600)); assert(pilot.refresh(4,400,1600));
    assert(pilot.expired(2000,1600)); assert(!pilot.refresh(4,2000,1600));
    pilot.clear(); assert(pilot.acquire(5,3000));
    // Exercise equality and unsigned rollover around arbitrary 32-bit clocks.
    uint32_t rnd=0x9e3779b9;
    for(unsigned i=0;i<4096;++i) {
      rnd^=rnd<<13; rnd^=rnd>>17; rnd^=rnd<<5;
      RemoteLease m; m.arm(rnd);
      assert(!m.expired(rnd+RemoteLease::ttl_ms-1));
      assert(m.expired(rnd+RemoteLease::ttl_ms));
      assert(!m.refresh(rnd+RemoteLease::ttl_ms));
      m.clear(); assert(!m.refresh(rnd+RemoteLease::ttl_ms+1));
      PilotLease q; assert(q.acquire(3,rnd));
      assert(!q.refresh(2,rnd+1599,1600));
      assert(!q.expired(rnd+1599,1600));
      assert(q.expired(rnd+1600,1600));
      assert(!q.refresh(3,rnd+1600,1600));
      q.clear(); assert(q.acquire(5,rnd+1601));
    }
}
