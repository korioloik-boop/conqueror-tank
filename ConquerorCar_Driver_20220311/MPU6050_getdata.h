#ifndef _MPU6050_getdata_H_
#define _MPU6050_getdata_H_

#include <Arduino.h>
#include "PeripheralSchedule.h"

class MPU6050_getdata
{
public:
  void Begin();
  void Tick(bool stationary);
  void RequestCalibration();
  bool MPU6050_dveGetEulerAngles(float *Yaw);
  // One freshly read bias-corrected raw Z sample; true on success.
  // Independent of the legacy yaw accumulator and its time base.
  bool ReadHeadingRate(int32_t &rate);

private:
  enum Phase : uint8_t { Probe, Clock, GyroRange, AccelRange, Wake, Calibrate, Ready, Unavailable };
  // Adds one resting sample. True once a whole window without movement has
  // become the new offset; a window with movement is dropped.
  bool collectOffset(int16_t sample);
  Phase phase = Probe;
  peripheral::Periodic schedule;
  uint8_t probes = 0, sampleCount = 0;
  int32_t sum = 0;
  int16_t lowest = 0, highest = 0;
  int16_t offset = 0;
  uint32_t lastTime = 0;
  float angle = 0;

public:
  static constexpr uint8_t offsetSamples = 100;
  static constexpr uint8_t offsetRefreshMs = 20;  // while standing: 2 s per window
  static constexpr int16_t maxRestSpread = 200;   // raw, about 1.5 degrees/s
  static constexpr int16_t maxOffset = 2620;      // data sheet: +/-20 degrees/s
};
#endif
