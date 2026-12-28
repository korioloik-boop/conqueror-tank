#include "../ConquerorCar_Driver_20220311/PeripheralSchedule.h"
#include "../ConquerorCar_Driver_20220311/MPU6050_getdata.h"
#include "Wire.h"
#include <cassert>
#include <climits>
#include <cstdio>
#include <cmath>

using namespace peripheral;
uint32_t clockMs;
FakeWire Wire;

static void periodicSampling() {
    Periodic p;
    assert(p.due(UINT32_MAX-5,10));
    assert(!p.due(3,10));
    assert(p.due(4,10));
    assert(!p.due(13,10));
    assert(p.due(100,10));
    assert(!p.due(100,10)); // missed slots do not cause catch-up bursts
    assert(!p.due(109,10));
    assert(p.due(110,10));
}

static void batteryIndicator() {
    BatteryLow low;
    for (unsigned i=0;i<249;++i) assert(!low.sample(true));
    assert(low.sample(true));
    for (unsigned i=0;i<300;++i) assert(low.sample(true));
    assert(!low.sample(false));
    for (unsigned i=0;i<249;++i) assert(!low.sample(true));
    assert(low.sample(true));
    assert(standbyRed(500));
    assert(standbyRed(529));
    assert(!standbyRed(530));
    assert(!standbyRed(559));
    assert(standbyRed(560));
}

static void rangeCapture() {
    volatile EchoCapture capture;
    uint16_t cm = 0;
    capture.begin(10000);
    assert(capture.busy());
    capture.edge(true,10200);
    assert(!capture.take(11000,cm));
    capture.edge(false,12520); // ordinary 40 cm echo
    assert(capture.take(12521,cm) && cm == 40);
    assert(!capture.busy());
    assert(!capture.take(12522,cm)); // cached result published only once

    // Same ordinary echo across micros() rollover.
    capture.begin(UINT32_MAX-100);
    capture.edge(true,99);
    capture.edge(false,2419);
    assert(capture.take(2420,cm) && cm == 40);

    // The internal sample must distinguish a missing return from an actual
    // measured 150 cm. The legacy wire sentinel belongs at the API boundary.
    capture.begin(20000);
    assert(!capture.take(31999,cm));
    assert(capture.take(32000,cm) && cm == 0);

    capture.begin(40000);
    capture.edge(true,40200);
    capture.edge(false,48900);
    assert(capture.take(48901,cm) && cm == 150);
    capture.begin(60000);
    capture.edge(true,60200);
    capture.edge(false,60257); // below the represented centimetre range
    assert(capture.take(60258,cm) && cm == 0);
    capture.begin(80000);
    capture.edge(true,80200);
    capture.edge(false,88958); // above the supported 150 cm range
    assert(capture.take(88959,cm) && cm == 0);
}

static void rangeValidity() {
    RangeCache result;
    assert(result.legacyDistance() == 150 && !result.valid(0));
    result.publish(100, 150);
    assert(result.legacyDistance() == 150 && result.valid(350));
    assert(!result.valid(351)); // a numeric cached value isn't current forever
    result.publish(400, 40);
    assert(result.legacyDistance() == 40 && result.valid(400));
    result.publish(460, 0); // invalid replaces previous good sample
    assert(result.legacyDistance() == 150 && !result.valid(461));
    result.publish(UINT32_MAX-10, 40);
    assert(result.valid(239));
    assert(!result.valid(240));
}

static void calibration() {
    MPU6050_getdata imu;
    Wire.regs[0x75] = 0x68;
    Wire.regs[0x6B] = 0x40; // sleep is the power-on default
    Wire.regs[0x1B] = 0x18;
    Wire.regs[0x1C] = 0x18;
    Wire.gyro(26);
    clockMs = 0;
    imu.Begin();
    assert(Wire.begun && Wire.timeoutUs == 2500 && Wire.resetOnTimeout);
    float angle = 0;
    // At most one register read/modify step per loop pass. No initial
    // blocking burst of 100 measurements; normal loop remains schedulable.
    for (; clockMs < 350; ++clockMs) {
        const auto previousReads = Wire.reads;
        const auto previousWrites = Wire.writes;
        imu.Tick(true);
        assert(Wire.reads - previousReads <= 1);
        assert(Wire.writes - previousWrites <= 1);
    }
    assert(Wire.writes == 4);
    assert((Wire.regs[0x6B] & 0x47) == 1);
    assert((Wire.regs[0x1B] & 0x18) == 0);
    assert((Wire.regs[0x1C] & 0x18) == 0);
    assert(Wire.gyroReads >= 100); // then a slower refresh while standing
    imu.RequestCalibration();
    const auto reads = Wire.gyroReads;
    // If the ordinary manual loop is active, don't collect a stationary
    // offset. There should be no reads until it is in standby again.
    for (; clockMs < 400; ++clockMs) imu.Tick(false);
    assert(Wire.gyroReads == reads);
    Wire.gyro(-12);
    for (; clockMs < 750; ++clockMs) imu.Tick(true);
    assert(Wire.gyroReads >= reads + 100);
    // The ordinary opt-in sample is independent of the legacy accumulator.
    // It uses the actual checked register read, bias and stock yaw sign.
    int32_t rate = 0;
    Wire.gyro(-12 + 131);
    const auto sampleReads = Wire.gyroReads;
    assert(imu.ReadHeadingRate(rate) && rate == -131);
    assert(Wire.gyroReads == sampleReads + 1);
    Wire.gyro(-12 - 262);
    assert(imu.ReadHeadingRate(rate) && rate == 262);
    Wire.gyro(-12);
    // A second calibration has its own independent sum, rather than an old
    // offset folded into the next hundred samples.
    assert(!imu.MPU6050_dveGetEulerAngles(&angle));
    assert(std::fabs(angle) < 0.001f);
}

int main() {
    periodicSampling();
    batteryIndicator();
    rangeCapture();
    rangeValidity();
    calibration();
    std::puts("Periodic sensor cache, echo timestamps, battery phase and staged IMU calibration passed");
}
