// A simple tracked chassis around the real gyro driver, heading assist and PWM
// ramp. It shows that the logic copes with unequal motors, dead zones, slip and
// a drifting gyro. The numbers are assumptions, not measurements of the robot.
#include "../ConquerorCar_Driver_20220311/HeadingAssist.h"
#include "../ConquerorCar_Driver_20220311/ManualDriveRamp.h"
#include "../ConquerorCar_Driver_20220311/MPU6050_getdata.h"
#include "Wire.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

uint32_t clockMs;
FakeWire Wire;

struct Random {
    uint32_t state;
    double next() { state = state * 1664525u + 1013904223u; return (state >> 8) / 16777216.0; }
    double range(double lo, double hi) { return lo + (hi - lo) * next(); }
};

struct Chassis {
    double gainR = 1, gainL = 1;  // full speed relative to nominal
    double deadR = 60, deadL = 60; // PWM below which a track stands still
    double lag = 0.1;              // s
    double slip = 0;               // random yaw disturbance, rad/s
    double bias = 0;               // gyro zero, degrees/s
    double noise = 0.1;            // gyro noise amplitude, degrees/s
    int gyroSign = 1;              // -1: sensor mounted upside down
};
constexpr double FullSpeed = 0.4, TrackWidth = 0.2; // m/s, effective m

struct Result {
    double along = 0, aside = 0, heading = 0, maxHeading = 0;
    bool exceeded = false; // a track got more PWM than requested, or reversed
};

static double trackSpeed(int pwm, double dead, double gain) {
    const double size = std::fabs(double(pwm));
    return size <= dead ? 0 : std::copysign((size - dead) / (255 - dead) * FullSpeed * gain, pwm);
}
static void showGyro(const Chassis &c, double clockwise, Random &rnd) {
    // Raw Z is counter-clockwise positive with the stock sensor position.
    Wire.gyro(int16_t(std::lround((c.bias - c.gyroSign * clockwise * 180 / M_PI +
                                   rnd.range(-c.noise, c.noise)) * 131)));
}
static void stand(MPU6050_getdata &imu, const Chassis &c, Random &rnd, uint32_t ms) {
    for (const uint32_t end = clockMs + ms; clockMs != end; ++clockMs) {
        showGyro(c, 0, rnd);
        imu.Tick(true);
    }
}

static Result drive(MPU6050_getdata &imu, const Chassis &c, Random &rnd, int16_t pwm,
                    bool assisted, double distance) {
    HeadingAssist assist;
    ManualDriveRamp ramp;
    Result r;
    double vr = 0, vl = 0, yaw = 0, push = 0;
    assist.request(pwm, pwm, assisted);
    ramp.target(pwm, pwm, clockMs);
    const uint32_t start = clockMs;
    uint32_t sampleAt = clockMs;
    while (std::fabs(r.along) < distance && clockMs - start < 60000 && std::fabs(yaw) < 1.5) {
        ++clockMs;
        const double turn = (vl - vr) / TrackWidth + push; // clockwise positive
        if (clockMs - start > 200 && clockMs % 250 == 0) push = rnd.range(-c.slip, c.slip);
        imu.Tick(false);
        if (assist.sampling() && int32_t(clockMs - sampleAt) >= 0) {
            sampleAt = clockMs + 20 + uint32_t(rnd.range(0, 6)); // busy main loop
            showGyro(c, turn, rnd);
            int32_t rate = 0;
            const bool valid = imu.ReadHeadingRate(rate);
            assist.sample(valid, rate, clockMs, ramp.applied_a, ramp.applied_b);
        }
        int16_t a, b;
        if (clockMs - ramp.last >= ManualDriveRamp::period_ms && assist.targets(clockMs, a, b))
            ramp.target(a, b, clockMs);
        ramp.tick(clockMs);
        for (int16_t applied : {ramp.applied_a, ramp.applied_b})
            if (std::abs(applied) > std::abs(pwm) || (applied && (applied < 0) != (pwm < 0)))
                r.exceeded = true;
        const double dt = 0.001;
        vr += (trackSpeed(ramp.applied_a, c.deadR, c.gainR) - vr) * dt / c.lag;
        vl += (trackSpeed(ramp.applied_b, c.deadL, c.gainL) - vl) * dt / c.lag;
        yaw += turn * dt;
        r.along += (vr + vl) / 2 * std::cos(yaw) * dt;
        r.aside += (vr + vl) / 2 * std::sin(yaw) * dt;
        r.maxHeading = std::fmax(r.maxHeading, std::fabs(yaw) * 180 / M_PI);
    }
    r.heading = yaw * 180 / M_PI;
    return r;
}

static void wake(MPU6050_getdata &imu, const Chassis &c, Random &rnd) {
    Wire = FakeWire{};
    Wire.regs[0x75] = 0x68;
    imu.Begin();
    stand(imu, c, rnd, 500);
}

// The agreed goal: at most 15 cm aside after 3 m, both ways, several speeds.
static void three_metres() {
    Random rnd{1};
    unsigned runs = 0, assistedGood = 0, plainGood = 0;
    double worst = 0;
    for (int i = 0; i < 300; ++i)
        for (int16_t pwm : {102, 128, 204, 255, -102, -128, -204, -255}) {
            Chassis c;
            c.gainR = rnd.range(0.92, 1.08);
            c.gainL = rnd.range(0.92, 1.08);
            c.deadR = rnd.range(45, 70);
            c.deadL = c.deadR + rnd.range(-8, 8);
            c.lag = rnd.range(0.05, 0.2);
            c.slip = 0.1;
            c.bias = rnd.range(-10, 10);
            MPU6050_getdata imu;
            wake(imu, c, rnd);
            c.bias += rnd.range(-1, 1); // warmed up since boot
            stand(imu, c, rnd, 4500);   // stands for a moment before driving
            const Result with = drive(imu, c, rnd, pwm, true, 3);
            const Result without = drive(imu, c, rnd, pwm, false, 3);
            assert(!with.exceeded && std::fabs(with.along) >= 3);
            ++runs;
            assistedGood += std::fabs(with.aside) <= 0.15;
            plainGood += std::fabs(without.along) >= 3 && std::fabs(without.aside) <= 0.15;
            worst = std::fmax(worst, std::fabs(with.aside));
        }
    std::printf("3 m within 15 cm: %u of %u assisted (worst %.2f m), %u without\n",
                assistedGood, runs, worst, plainGood);
    assert(assistedGood * 100 >= runs * 99);
    assert(plainGood * 2 < runs); // otherwise the model proves nothing
}

// A constant motor difference must not leave a constant course error.
static void no_permanent_error() {
    Random rnd{2};
    for (int16_t pwm : {102, 204, -102, -204}) {
        Chassis c;
        c.gainL = 1.12;
        c.noise = 0;
        MPU6050_getdata imu;
        wake(imu, c, rnd);
        const Result r = drive(imu, c, rnd, pwm, true, 3);
        assert(std::fabs(r.heading) < 1 && r.maxHeading < 4);
    }
}

static double biasError(MPU6050_getdata &imu, const Chassis &c, Random &rnd) {
    double sum = 0;
    for (int i = 0; i < 200; ++i) {
        showGyro(c, 0, rnd);
        int32_t rate = 0;
        assert(imu.ReadHeadingRate(rate));
        sum += rate / 131.0;
    }
    return std::fabs(sum / 200);
}
static void gyro_zero() {
    Random rnd{3};
    Chassis c;
    c.bias = 3;
    MPU6050_getdata imu;
    Wire = FakeWire{};
    Wire.regs[0x75] = 0x68;
    imu.Begin();
    int32_t rate;
    // Switched on in someone's hand: no offset until the robot stands still.
    for (const uint32_t end = clockMs + 3000; clockMs != end; ++clockMs) {
        showGyro(c, std::sin(clockMs / 60.0) * 0.5, rnd);
        imu.Tick(true);
    }
    assert(!imu.ReadHeadingRate(rate));
    stand(imu, c, rnd, 500);
    assert(biasError(imu, c, rnd) < 0.05);

    c.bias = 4; // temperature drift is followed on the next stop
    stand(imu, c, rnd, 4500);
    assert(biasError(imu, c, rnd) < 0.05);

    // Neither being carried nor a stop shorter than a window changes it.
    for (const uint32_t end = clockMs + 5000; clockMs != end; ++clockMs) {
        showGyro(c, std::sin(clockMs / 60.0) * 0.5, rnd);
        imu.Tick(true);
    }
    assert(biasError(imu, c, rnd) < 0.05);
    c.bias = 9;
    imu.Tick(false);
    stand(imu, c, rnd, 1000);
    imu.Tick(false);
    stand(imu, c, rnd, 1000);
    c.bias = 4;
    assert(biasError(imu, c, rnd) < 0.05);
}

// If the sensor sits upside down the assist makes things worse, but it gives up
// at its error limit and never leaves the requested PWM range.
static void wrong_sign_is_bounded() {
    Random rnd{4};
    Chassis c;
    c.gainL = 1.05;
    c.gyroSign = -1;
    MPU6050_getdata imu;
    wake(imu, c, rnd);
    const Result r = drive(imu, c, rnd, 128, true, 3);
    assert(!r.exceeded && r.maxHeading > 30);
}

int main() {
    three_metres();
    no_permanent_error();
    gyro_zero();
    wrong_sign_is_bounded();
    std::puts("Straight driving on the chassis model passed");
}
