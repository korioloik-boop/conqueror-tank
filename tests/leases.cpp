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
    motor.arm(5000,RemoteLease::manual_ttl_ms); // held manual drive
    assert(motor.refresh(5700)&&!motor.expired(6499)&&motor.expired(6500));
    motor.arm(7000); assert(!motor.expired(8799)&&motor.expired(8800));
    PilotLease pilot;
    assert(pilot.acquire(4,100)); assert(!pilot.acquire(5,200));
    assert(!pilot.refresh(5,300,1600)); assert(pilot.refresh(4,400,1600));
    assert(pilot.expired(2000,1600)); assert(!pilot.refresh(4,2000,1600));
    pilot.clear(); assert(pilot.acquire(5,3000));
}
