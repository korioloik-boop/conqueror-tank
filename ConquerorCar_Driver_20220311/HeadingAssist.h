#pragma once
#include <stdint.h>

// Optional steering assistance for an explicitly straight manual command.
// This object only suggests bounded PWM targets for the existing ramp.
// It cannot arm a lease, enable a motor, or create a motion command.
class HeadingAssist {
public:
  static constexpr uint16_t samplePeriodMs = 20;
  static constexpr uint16_t maxSampleAgeMs = 60;
  // Nominal gains, chosen with the chassis model in tests/straight_drive.cpp.
  // They still have to be confirmed on the robot.
  static constexpr uint8_t pwmPerDegree = 6;
  static constexpr uint8_t pwmPerDegreeSecond = 6;
  static constexpr uint8_t maxTrimPercent = 30;
  static constexpr uint8_t maxTrimPWM = 64;
  // After a turn the chassis keeps rotating for a moment although both
  // tracks already get equal PWM. Do not take that moment as the course.
  static constexpr uint16_t settleMs = 200;
  static constexpr int32_t rawMsPerDegree = 131000L; // MPU6050 +/-250 dps
  static constexpr int32_t maxHeadingError = 30L * rawMsPerDegree;

  bool requested() const { return base_ != 0; }
  bool sampling() const { return requested() && !blocked_; }

  void clear() {
    if (!requested()) return;
    base_ = 0;
    resetReference();
  }

  // Never infer intent from equal targets. Equal, nonzero signed PWM is an
  // additional guard; the caller must explicitly opt in for each command.
  void request(int16_t a, int16_t b, bool enabled) {
    if (!enabled || !a || a != b || a < -255 || a > 255) {
      clear();
      return;
    }
    // Ordinary speed changes in the same direction retain the reference.
    // Reversal, or a fresh explicit request after assistance disabled, does not.
    if (!requested() || (a < 0) != (base_ < 0) || blocked_)
      resetReference();
    base_ = a;
  }

  // Called only by scheduled peripheral sampling, never from the motor tick.
  // rate is bias-corrected raw Z in the stock ELEGOO yaw-sign convention.
  void sample(bool valid, int32_t rate, uint32_t now,
              int16_t appliedA, int16_t appliedB) {
    if (!sampling()) return;
    if (!valid || rate < -65535L || rate > 65535L) {
      disable();
      return;
    }
    if (!tracking_) {
      // Do not capture a course while the previous deliberate turn or
      // reverse ramp is still applying unequal/opposite PWM.
      if (appliedA != appliedB ||
          (appliedA != 0 && (appliedA < 0) != (base_ < 0))) {
        settling_ = true;
        lastSample_ = now;
        return;
      }
      if (settling_ && uint32_t(now - lastSample_) < settleMs) return;
      lastSample_ = now;
      tracking_ = true;
      return;
    }
    const uint32_t dt = now - lastSample_;
    if (!dt) return;
    if (dt > maxSampleAgeMs) {
      disable();
      return;
    }
    lastSample_ = now;
    // Integrate all corrected samples using actual elapsed time. Accumulate
    // raw*ms before division so slow rotation is not lost each tick.
    // Bounds on rate, dt and previous error keep the sum within int32_t.
    relative_ += rate * int32_t(dt);
    if (relative_ > maxHeadingError || relative_ < -maxHeadingError) {
      disable(); // no large recovery turns or stale course pursuit
      return;
    }
    // Remember the trim this chassis needs, in 1/16 degree * ms. Without it
    // the course error itself would have to stay in place to provide the trim.
    // Never beyond the trim limit, so there is no surplus to unwind later.
    const int32_t bound = int32_t(trimLimit()) * integralPerPWM;
    integral_ += relative_ / (rawMsPerDegree / 16) * int32_t(dt);
    if (integral_ > bound) integral_ = bound;
    else if (integral_ < -bound) integral_ = -bound;
  }

  // Called at the existing 20 ms ramp cadence; no sensor I/O. PI feedback
  // based on the WPILib TeleOp heading-stabilization idea.
  // Preserve the driver's cap: only slow one side, never boost or reverse.
  bool targets(uint32_t now, int16_t &a, int16_t &b) {
    if (!requested()) return false;
    a = b = base_;
    if (!tracking_ || blocked_) return true;
    if (uint32_t(now - lastSample_) > maxSampleAgeMs) {
      disable();
      return true;
    }
    const int16_t limit = trimLimit();
    // At most 180 + 64 PWM before the limit is applied.
    int16_t error = int16_t(relative_ / (rawMsPerDegree / pwmPerDegree)) +
                    int16_t(integral_ / integralPerPWM);
    if (error > limit) error = limit;
    else if (error < -limit) error = -limit;
    const int16_t trim = error < 0 ? -error : error;
    if (!trim) return true;
    // Same physical yaw correction convention as the stock ELEGOO formula;
    // a backward request swaps the slow side. Physical sign is unverified.
    const bool slowA = (error < 0) == (base_ > 0);
    const int16_t slower = base_ > 0 ? base_ - trim : base_ + trim;
    if (slowA) a = slower;
    else b = slower;
    return true;
  }

private:
  int16_t base_ = 0;
  bool tracking_ = false, blocked_ = false;
  uint32_t lastSample_ = 0;
  int32_t relative_ = 0;
  int32_t integral_ = 0;
  bool settling_ = false;

  static constexpr int32_t integralPerPWM = 16000L / pwmPerDegreeSecond;

  int16_t trimLimit() const {
    const int16_t limit = int16_t((base_ < 0 ? -base_ : base_) * maxTrimPercent / 100);
    return limit > maxTrimPWM ? int16_t(maxTrimPWM) : limit;
  }

  void resetReference() {
    tracking_ = blocked_ = settling_ = false;
    lastSample_ = 0;
    relative_ = integral_ = 0;
  }
  void disable() {
    // Fall back to the original request, without re-engaging on sensor data
    // alone. A later explicit flagged command can establish a new reference.
    tracking_ = false;
    blocked_ = true;
    relative_ = integral_ = 0;
  }
};
