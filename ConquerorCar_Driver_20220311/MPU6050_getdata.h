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

private:
  enum Phase : uint8_t { Probe, Clock, GyroRange, AccelRange, Wake, Calibrate, Ready, Unavailable };
  Phase phase = Probe;
  peripheral::Periodic schedule;
  uint8_t probes = 0, sampleCount = 0;
  int32_t sum = 0;
  int16_t offset = 0;
  uint32_t lastTime = 0;
  float angle = 0;
};
#endif
