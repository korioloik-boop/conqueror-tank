#include "MPU6050_getdata.h"
#include "MPU6050.h"
#include <Wire.h>
#include <math.h>

namespace {
constexpr uint8_t address = MPU6050_DEFAULT_ADDRESS;

// Wire waits have an AVR core timeout, not merely an application timeout
// checked after the blocking call. No uninitialized data is used on failure.
bool readRegisters(uint8_t reg, uint8_t *out, uint8_t count)
{
  Wire.clearWireTimeoutFlag();
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(address, count) != count || Wire.getWireTimeoutFlag()) {
    while (Wire.available()) Wire.read(); // at most the just-requested bytes
    return false;
  }
  for (uint8_t i = 0; i < count; ++i) out[i] = Wire.read();
  return true;
}

bool modifyRegister(uint8_t reg, uint8_t mask, uint8_t value)
{
  uint8_t old;
  if (!readRegisters(reg, &old, 1)) return false;
  Wire.beginTransmission(address);
  Wire.write(reg);
  Wire.write((old & ~mask) | value);
  return Wire.endTransmission() == 0 && !Wire.getWireTimeoutFlag();
}

bool readGyroZ(int16_t &value)
{
  uint8_t data[2];
  if (!readRegisters(MPU6050_RA_GYRO_ZOUT_H, data, sizeof(data))) return false;
  value = int16_t(uint16_t(data[0]) << 8 | data[1]);
  return true;
}
}

void MPU6050_getdata::Begin()
{
  Wire.begin();
  Wire.setWireTimeout(2500, true);
}

void MPU6050_getdata::RequestCalibration()
{
  // Boot calibration may already be in progress. Do not restart it.
  if (phase != Ready) return;
  phase = Calibrate;
  sampleCount = 0;
}

bool MPU6050_getdata::collectOffset(int16_t sample)
{
  if (!sampleCount) {
    sum = 0;
    lowest = highest = sample;
  }
  if (sample < lowest) lowest = sample;
  if (sample > highest) highest = sample;
  sum += sample;
  if (++sampleCount < offsetSamples) return false;
  sampleCount = 0;
  const int16_t mean = int16_t(sum / offsetSamples);
  // Being carried or still rolling out is not a zero offset.
  if (int32_t(highest) - lowest > maxRestSpread || mean > maxOffset || mean < -maxOffset)
    return false;
  offset = mean;
  return true;
}

void MPU6050_getdata::Tick(bool stationary)
{
  if (phase == Unavailable) return;
  if (phase >= Calibrate && !stationary) {
    // Do not collect an offset across active movement.
    sampleCount = 0;
    return;
  }
  if (!schedule.due(millis(), phase == Ready ? offsetRefreshMs : phase == Probe ? 10 : 2)) return;

  if (phase == Ready) {
    // The zero offset moves with temperature. Follow it whenever the robot
    // stands still. A failed read only costs this window, not the sensor.
    int16_t sample;
    if (readGyroZ(sample)) collectOffset(sample);
    else sampleCount = 0;
    return;
  }

  // Preserve the stock MPU6050 configuration, one operation per invocation.
  bool ok = false;
  switch (phase) {
    case Probe: {
      uint8_t id;
      if (readRegisters(MPU6050_RA_WHO_AM_I, &id, 1) && (id & 0x7e) == 0x68) {
        phase = Clock;
      } else if (++probes >= 11) {
        phase = Unavailable;
      }
      return;
    }
    case Clock:
      ok = modifyRegister(MPU6050_RA_PWR_MGMT_1, 0x07, MPU6050_CLOCK_PLL_XGYRO);
      if (ok) phase = GyroRange;
      break;
    case GyroRange:
      ok = modifyRegister(MPU6050_RA_GYRO_CONFIG, 0x18, 0);
      if (ok) phase = AccelRange;
      break;
    case AccelRange:
      ok = modifyRegister(MPU6050_RA_ACCEL_CONFIG, 0x18, 0);
      if (ok) phase = Wake;
      break;
    case Wake:
      ok = modifyRegister(MPU6050_RA_PWR_MGMT_1, 0x40, 0);
      if (ok) phase = Calibrate;
      break;
    case Calibrate: {
      int16_t sample;
      ok = readGyroZ(sample);
      if (ok && collectOffset(sample)) {
        lastTime = millis();
        phase = Ready;
      }
      break;
    }
    default:
      return;
  }
  if (!ok) phase = Unavailable;
}

// Existing legacy heading correction receives the same integral while ready.
// It never attempts to use a missing/partially read gyro sample.
bool MPU6050_getdata::MPU6050_dveGetEulerAngles(float *Yaw)
{
  const uint32_t now = millis();
  int16_t gz;
  if (phase != Ready || !readGyroZ(gz)) {
    lastTime = now;
    return true;
  }
  const float dt = uint32_t(now - lastTime) / 1000.0f;
  lastTime = now;
  float gyroz = -(float(gz) - offset) / 131.0f * dt;
  if (fabs(gyroz) < 0.05f) gyroz = 0.0f;
  angle += gyroz;
  *Yaw = angle;
  return false;
}


// Called only by scheduled manual heading assistance. Reuse the checked,
// timeout-enabled register access and stationary calibration; no integration
// or stale yaw from the legacy mode, and no retry loop.
bool MPU6050_getdata::ReadHeadingRate(int32_t &rate)
{
  int16_t gz;
  if (phase != Ready || !readGyroZ(gz)) return false;
  rate = int32_t(offset) - gz;
  return true;
}
