#pragma once
#include <stdint.h>

// Optional steering assistance for an explicitly straight manual command.
// This object only suggests bounded PWM targets for the existing ramp.
// It cannot arm a lease, enable a motor, or create a motion command.
class HeadingAssist {
public:
  static constexpr uint16_t samplePeriodMs = 20;
  static constexpr uint16_t maxSampleAgeMs = 60;
  static constexpr uint8_t maxTrimPWM = 24;
  static constexpr int32_t rawMsPerDegree = 131000L; // MPU6050 +/-250 dps
  static constexpr int32_t maxHeadingError = 30L * rawMsPerDegree;

  // Optional field contract, independent of any specific JSON library.
  // The actual ArduinoJson member and a small native-test value expose
  // is<T>/as<T>; only integer 1 is an explicit opt-in.
  template<class Value>
  static bool optInFlag(const Value &flag) {
    return flag.template is<int>() && flag.template as<int>() == 1;
  }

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
          (appliedA != 0 && (appliedA < 0) != (base_ < 0))) return;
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
    if (relative_ > maxHeadingError || relative_ < -maxHeadingError)
      disable(); // no large recovery turns or stale course pursuit
  }

  // Called at the existing 20 ms ramp cadence; no sensor I/O. P feedback
  // based on the WPILib TeleOp heading-stabilization idea, nominal 1 PWM/deg.
  // Preserve the driver's cap: only slow one side, never boost or reverse.
  bool targets(uint32_t now, int16_t &a, int16_t &b) {
    if (!requested()) return false;
    a = b = base_;
    if (!tracking_ || blocked_) return true;
    if (uint32_t(now - lastSample_) > maxSampleAgeMs) {
      disable();
      return true;
    }
    const uint16_t magnitude = uint16_t(base_ < 0 ? -base_ : base_);
    uint8_t limit = uint8_t(magnitude / 5);
    if (limit > maxTrimPWM) limit = maxTrimPWM;
    const int32_t error = relative_ / rawMsPerDegree;
    uint8_t trim = uint8_t(error < 0 ? -error : error);
    if (trim > limit) trim = limit;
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

  void resetReference() {
    tracking_ = blocked_ = false;
    lastSample_ = 0;
    relative_ = 0;
  }
  void disable() {
    // Fall back to the original request, without re-engaging on sensor data
    // alone. A later explicit flagged command can establish a new reference.
    tracking_ = false;
    blocked_ = true;
    relative_ = 0;
  }
};
