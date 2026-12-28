/*
 * @Author: ELEGOO
 * @Date: 2019-10-22 11:59:09
 * @LastEditTime: 2021-04-27 18:06:51
 * @LastEditors: Changhua
 * @Description: conqueror robot tank
 * @FilePath: 
 */
#include <HardwareSerial.h>
#include <stdio.h>
#include <string.h>
#include "ApplicationFunctionSet_xxx0.h"
#include "DeviceDriverSet_xxx0.h"

#include "ArduinoJson-v6.11.1.h" //ArduinoJson
#include "MPU6050_getdata.h"
#include "RemoteLease.h"
#include "LightingState.h"
#include "ManualDriveRamp.h"
#include "ManualMotionIntent.h"
#include "ManualWireNumber.h"
#include "HeadingAssist.h"
#include "PeripheralSchedule.h"


#define _is_print 1
#define _Test_print 0

ApplicationFunctionSet Application_FunctionSet;

/*Hardware device object list*/
MPU6050_getdata AppMPU6050getdata;
DeviceDriverSet_RBGLED AppRBG_LED;
DeviceDriverSet_Key AppKey;
DeviceDriverSet_ITR20001 AppITR20001;
DeviceDriverSet_Voltage AppVoltage;

DeviceDriverSet_Motor AppMotor;
DeviceDriverSet_ULTRASONIC AppULTRASONIC;
DeviceDriverSet_Servo AppServo;
/*f(x) int */
static boolean
function_xxx(long x, long s, long e) //f(x)
{
  if (s <= x && x <= e)
    return true;
  else
    return false;
}

/*Movement Direction Control List*/
enum ConquerorCarMotionControl
{
  Forward,       //(1)
  Backward,      //(2)
  Left,          //(3)
  Right,         //(4)
  LeftForward,   //(5)
  LeftBackward,  //(6)
  RightForward,  //(7)
  RightBackward, //(8)
  stop_it        //(9)
};               //direction方向:（1）、（2）、 （3）、（4）、（5）、（6）

/*Mode Control List*/
enum ConquerorCarFunctionalModel
{
  Standby_mode,           /*Standby Mode*/
  TraceBased_mode,        /*Line Tracking Mode*/
  ObstacleAvoidance_mode, /*Obstacle Avoidance Mode*/
  Follow_mode,            /*Following Mode*/
  Rocker_mode,            /*Rocker Control Mode*/
  CMD_inspect,
  CMD_Programming_mode,                   /*Programming Mode*/
  CMD_ClearAllFunctions_Standby_mode,     /*Clear All Functions And Enter Standby Mode*/
  CMD_ClearAllFunctions_Programming_mode, /*Clear All Functions And Enter Programming Mode*/
  CMD_MotorControl,                       /*Motor Control Mode*/
  CMD_CarControl_TimeLimit,               /*Car Movement Direction Control With Time Limit*/
  CMD_CarControl_NoTimeLimit,             /*Car Movement Direction Control Without Time Limit*/
  CMD_MotorControl_Speed,                 /*Motor Speed Control*/
  CMD_ServoControl,                       /*Servo Motor Control*/
  CMD_TankDrive,                          /*Independent left/right track drive (custom, N120)*/
  CMD_ArcadeDrive,                        /*Manual body demand (custom, N122)*/

};

/*Application Management list*/
struct Application_xxx
{
  ConquerorCarMotionControl Motion_Control;
  ConquerorCarFunctionalModel Functional_Mode;
  unsigned long CMD_CarControl_Millis;
};
Application_xxx Application_ConquerorCarxxx0;
static RemoteLease remoteLease;
static LightingState lighting;
static String lightingAckTag, timedDriveAckTag;

// The legacy sensor modes keep their existing direct PWM/control logic.
// Only ordinary manual modes acquire a ramp target.
static ManualDriveRamp manualDrive;
static HeadingAssist headingAssist;
static ConquerorCarFunctionalModel rampMode;
static bool manualMode()
{
  const auto mode = Application_ConquerorCarxxx0.Functional_Mode;
  return mode == Rocker_mode || mode == CMD_TankDrive || mode == CMD_ArcadeDrive ||
         mode == CMD_MotorControl || mode == CMD_MotorControl_Speed ||
         mode == CMD_CarControl_TimeLimit || mode == CMD_CarControl_NoTimeLimit;
}

static void setMotor(bool da, uint8_t sa, bool db, uint8_t sb, bool enabled,
                     bool headingRequested = false)
{
  if (!enabled || (!sa && !sb) || !manualMode()) {
    headingAssist.clear();
    manualDrive.stop();
    AppMotor.DeviceDriverSet_Motor_control(da, sa, db, sb, enabled && (sa || sb));
    return;
  }
  if (!manualDrive.active()) {
    // Drop any previous non-manual output before starting a ramp at zero.
    AppMotor.DeviceDriverSet_Motor_control(direction_just, 0, direction_just, 0, control_disable);
  }
  const auto nextMode = Application_ConquerorCarxxx0.Functional_Mode;
  if (rampMode != nextMode) headingAssist.clear();
  rampMode = nextMode;
  const int16_t a = da ? int16_t(sa) : -int16_t(sa);
  const int16_t b = db ? int16_t(sb) : -int16_t(sb);
  headingAssist.request(a, b, headingRequested &&
                        (rampMode == CMD_TankDrive || rampMode == CMD_ArcadeDrive));
  manualDrive.target(a, b, millis());
}


// Stop both outputs independently of the link and regardless of current mode.
void ApplicationFunctionSet::RemoteSafetyTick(void)
{
  if (remoteLease.expired(millis())) {
    remoteLease.clear();
    setMotor(direction_just, 0, direction_just, 0, control_disable);
    Application_ConquerorCarxxx0.Motion_Control = stop_it;
    Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
  }
}

void ApplicationFunctionSet::ManualMotionTick(void)
{
  RemoteSafetyTick();
  if (rampMode != Application_ConquerorCarxxx0.Functional_Mode) {
    headingAssist.clear();
    if (manualDrive.active()) setMotor(direction_just, 0, direction_just, 0, control_disable);
    return;
  }
  const uint32_t now = millis();
  // A derived target must never start a stopped ramp or replace its lease.
  if (headingAssist.requested() && (!remoteLease.active || !manualDrive.active())) headingAssist.clear();
  // The main-loop motor tick consumes only a cached estimate. Apply P
  // steering to the target, not directly to output, preserving ramp limits.
  if (headingAssist.requested() &&
      uint32_t(now - manualDrive.last) >= ManualDriveRamp::period_ms) {
    int16_t a, b;
    if (headingAssist.targets(now, a, b)) manualDrive.target(a, b, now);
  }
  if (manualDrive.tick(now)) {
    const int16_t a = manualDrive.applied_a, b = manualDrive.applied_b;
    AppMotor.DeviceDriverSet_Motor_control(a >= 0, uint8_t(a < 0 ? -a : a),
                                          b >= 0, uint8_t(b < 0 ? -b : b), a || b);
  }
}

void ApplicationFunctionSet_ConquerorCarLinearMotionControl(ConquerorCarMotionControl direction, uint8_t directionRecord, uint8_t speed, uint8_t Kp, uint8_t UpperLimit);
void ApplicationFunctionSet_ConquerorCarMotionControl(ConquerorCarMotionControl direction, uint8_t is_speed);

void ApplicationFunctionSet::ApplicationFunctionSet_Init(void)
{
  Serial.begin(9600);
  AppVoltage.DeviceDriverSet_Voltage_Init();
  AppMotor.DeviceDriverSet_Motor_Init();
  AppServo.DeviceDriverSet_Servo_Init(90);
  AppKey.DeviceDriverSet_Key_Init();
  AppRBG_LED.DeviceDriverSet_RBGLED_Init(20);
  AppULTRASONIC.DeviceDriverSet_ULTRASONIC_Init();
  AppITR20001.DeviceDriverSet_ITR20001_Init();
  AppMPU6050getdata.Begin();
  Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
  // Prime the caches and launch the first echo. No calibration wait or
  // unbounded serial-drain loop before accepting ordinary commands.
  ApplicationFunctionSet_SensorDataUpdate();
  // Preserve the boot input reset, but discard only the current buffered
  // bytes instead of waiting for a continuously arriving stream to stop.
  for (int pending = Serial.available(); pending > 0; --pending) Serial.read();
}

/*
  Straight line movement control：For dual-drive motors, due to frequent motor coefficient deviations and many external interference factors, 
  it is difficult for the car to achieve relative Straight line movement. For this reason, the feedback of the yaw control loop is added.
  direction：only forward/backward
  directionRecord：Used to update the direction and position data (Yaw value) when entering the function for the first time.
  speed：the speed range is 0~255
  Kp：Position error proportional constant（The feedback of improving location resuming status，will be modified according to different mode），improve damping control.
  UpperLimit：Maximum output upper limit control
*/
static void ApplicationFunctionSet_ConquerorCarLinearMotionControl(ConquerorCarMotionControl direction, uint8_t directionRecord, uint8_t speed, uint8_t Kp, uint8_t UpperLimit)
{
  static float Yaw; //Yaw
  static float yaw_So = 0;
  static uint8_t en = 110;
  static unsigned long is_time;

  if (en != directionRecord || millis() - is_time > 10)
  {
    setMotor(/*direction_A*/ direction_void, /*speed_A*/ 0,
                                            /*direction_B*/ direction_void, /*speed_B*/ 0, /*controlED*/ control_enable); //Motor control
    AppMPU6050getdata.MPU6050_dveGetEulerAngles(&Yaw);

    is_time = millis();
  }
  // if (en != directionRecord)
  if (en != directionRecord || Application_FunctionSet.Car_LeaveTheGround == false)
  {
    en = directionRecord;
    yaw_So = Yaw;
  }
  //Add proportional constant Kp to increase rebound effect
  int R = (Yaw - yaw_So) * Kp + speed;
  if (R > UpperLimit)
  {
    R = UpperLimit;
  }
  else if (R < 10)
  {
    R = 10;
  }

  int L = (yaw_So - Yaw) * Kp + speed;
  if (L > UpperLimit)
  {
    L = UpperLimit;
  }
  else if (L < 10)
  {
    L = 10;
  }

  if (direction == Forward) //Forward
  {
    setMotor(/*direction_A*/ direction_just, /*speed_A*/ R,
                                           /*direction_B*/ direction_just, /*speed_B*/ L, /*controlED*/ control_enable);
  }
  else if (direction == Backward) //Backward
  {
    setMotor(/*direction_A*/ direction_back, /*speed_A*/ L,
                                           /*direction_B*/ direction_back, /*speed_B*/ R, /*controlED*/ control_enable);
  }
}
/*
  Movement Direction Control:
  Input parameters:     1# direction:Forward（1）、Backward（2）、 Left（3）、Right（4）、LeftForward（5）、LeftBackward（6）、RightForward（7）RightBackward（8）
                        2# speed(0--255)
*/
static void ApplicationFunctionSet_ConquerorCarMotionControl(ConquerorCarMotionControl direction, uint8_t is_speed)
{
  //ApplicationFunctionSet Application_FunctionSet;
  static uint8_t directionRecord = 0;
  uint8_t Kp, UpperLimit;
  uint8_t speed = is_speed;
  //Control mode that requires straight line movement adjustment（Car will has movement offset easily in the below mode，the movement cannot achieve the effect of a relatively straight direction
  //so it needs to add control adjustment）
  switch (Application_ConquerorCarxxx0.Functional_Mode)
  {
  case Rocker_mode:
    Kp = 10;
    UpperLimit = 255;
    break;
  case ObstacleAvoidance_mode:
    Kp = 2;
    UpperLimit = 180;
    break;
  case Follow_mode:
    Kp = 2;
    UpperLimit = 180;
    break;
  case CMD_CarControl_TimeLimit:
    Kp = 2;
    UpperLimit = 180;
    break;
  case CMD_CarControl_NoTimeLimit:
    Kp = 2;
    UpperLimit = 180;
    break;
  default:
    Kp = 10;
    UpperLimit = 255;
    break;
  }
  switch (direction)
  {
  case /* constant-expression */
      Forward:
    /* code */
    if (manualMode() || Application_ConquerorCarxxx0.Functional_Mode == TraceBased_mode)
    {
      setMotor(/*direction_A*/ direction_just, /*speed_A*/ speed,
                                             /*direction_B*/ direction_just, /*speed_B*/ speed, /*controlED*/ control_enable); //Motor control
    }
    else
    { //When moving forward, enter the direction and position approach control loop processing
      ApplicationFunctionSet_ConquerorCarLinearMotionControl(Forward, directionRecord, speed, Kp, UpperLimit);
      directionRecord = 1;
    }

    break;
  case /* constant-expression */ Backward:
    /* code */
    if (manualMode() || Application_ConquerorCarxxx0.Functional_Mode == TraceBased_mode)
    {
      setMotor(/*direction_A*/ direction_back, /*speed_A*/ speed,
                                             /*direction_B*/ direction_back, /*speed_B*/ speed, /*controlED*/ control_enable); //Motor control
    }
    else
    { //When moving backward, enter the direction and position approach control loop processing
      ApplicationFunctionSet_ConquerorCarLinearMotionControl(Backward, directionRecord, speed, Kp, UpperLimit);
      directionRecord = 2;
    }

    break;
  case /* constant-expression */ Left:
    /* code */
    directionRecord = 3;
    setMotor(/*direction_A*/ direction_just, /*speed_A*/ speed,
                                           /*direction_B*/ direction_back, /*speed_B*/ speed, /*controlED*/ control_enable); //Motor control
    break;
  case /* constant-expression */ Right:
    /* code */
    directionRecord = 4;
    setMotor(/*direction_A*/ direction_back, /*speed_A*/ speed,
                                           /*direction_B*/ direction_just, /*speed_B*/ speed, /*controlED*/ control_enable); //Motor control
    break;
  case /* constant-expression */ LeftForward:
    /* code */
    directionRecord = 5;
    setMotor(/*direction_A*/ direction_just, /*speed_A*/ speed,
                                           /*direction_B*/ direction_just, /*speed_B*/ speed / 2, /*controlED*/ control_enable); //Motor control
    break;
  case /* constant-expression */ LeftBackward:
    /* code */
    directionRecord = 6;
    setMotor(/*direction_A*/ direction_back, /*speed_A*/ speed,
                                           /*direction_B*/ direction_back, /*speed_B*/ speed / 2, /*controlED*/ control_enable); //Motor control
    break;
  case /* constant-expression */ RightForward:
    /* code */
    directionRecord = 7;
    setMotor(/*direction_A*/ direction_just, /*speed_A*/ speed / 2,
                                           /*direction_B*/ direction_just, /*speed_B*/ speed, /*controlED*/ control_enable); //Motor control
    break;
  case /* constant-expression */ RightBackward:
    /* code */
    directionRecord = 8;
    setMotor(/*direction_A*/ direction_back, /*speed_A*/ speed / 2,
                                           /*direction_B*/ direction_back, /*speed_B*/ speed, /*controlED*/ control_enable); //Motor control
    break;
  case /* constant-expression */ stop_it:
    /* code */
    directionRecord = 9;
    setMotor(/*direction_A*/ direction_void, /*speed_A*/ 0,
                                           /*direction_B*/ direction_void, /*speed_B*/ 0, /*controlED*/ control_disable); //Motor control
    break;
  default:
    directionRecord = 10;
    break;
  }
}
/*
 Robot car update sensors' data:Partial update (selective update)
*/
void ApplicationFunctionSet::ApplicationFunctionSet_SensorDataUpdate(void)
{
  static peripheral::Periodic batterySchedule, lineSchedule, headingSchedule;
  static peripheral::BatteryLow batteryLow;
  const uint32_t now = millis();

  // All consumers use the same coherent three-channel ADC snapshot.
  if (lineSchedule.due(now, 10)) {
    TrackingData_R = AppITR20001.DeviceDriverSet_ITR20001_getAnaloguexxx_R();
    TrackingData_M = AppITR20001.DeviceDriverSet_ITR20001_getAnaloguexxx_M();
    TrackingData_L = AppITR20001.DeviceDriverSet_ITR20001_getAnaloguexxx_L();
    TrackingDetectionStatus_R = function_xxx(TrackingData_R, TrackingDetection_S, TrackingDetection_E);
    TrackingDetectionStatus_M = function_xxx(TrackingData_M, TrackingDetection_S, TrackingDetection_E);
    TrackingDetectionStatus_L = function_xxx(TrackingData_L, TrackingDetection_S, TrackingDetection_E);
    Car_LeaveTheGround = !(TrackingData_R > TrackingDetection_V &&
                            TrackingData_M > TrackingDetection_V &&
                            TrackingData_L > TrackingDetection_V);
  }

  if (batterySchedule.due(now, 11)) {
    VoltageData_V = AppVoltage.DeviceDriverSet_Voltage_getAnalogue();
    VoltageDetectionStatus = batteryLow.sample(VoltageData_V < VoltageDetection);
  }

  AppULTRASONIC.Tick();
  const auto mode = Application_ConquerorCarxxx0.Functional_Mode;
  // Obstacle mode explicitly requests a fresh measurement at its existing
  // check points. Other modes share the continuously refreshed range cache.
  if (mode != ObstacleAvoidance_mode)
    AppULTRASONIC.Start(mode == Follow_mode ? 60 : 200);
  AppMPU6050getdata.Tick(mode == Standby_mode || mode == CMD_Programming_mode);
  // One bounded Wire read at most every 20 ms, only for the current
  // explicit heading-assist request. No calibration or sensor wait in STOP.
  if ((mode == CMD_TankDrive || mode == CMD_ArcadeDrive) && headingAssist.sampling() &&
      headingSchedule.due(millis(), HeadingAssist::samplePeriodMs)) {
    int32_t rate = 0;
    const bool valid = AppMPU6050getdata.ReadHeadingRate(rate);
    headingAssist.sample(valid, rate, millis(),
                         manualDrive.applied_a, manualDrive.applied_b);
  }
}
/*
  Startup operation requirement：
*/
void ApplicationFunctionSet::ApplicationFunctionSet_Bootup(void)
{
  Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
}

static void CMD_Lighting(uint8_t is_LightingSequence, int8_t is_LightingColorValue_R, uint8_t is_LightingColorValue_G, uint8_t is_LightingColorValue_B)
{
  switch (is_LightingSequence)
  {
  case 0:
    AppRBG_LED.DeviceDriverSet_RBGLED_Color(NUM_LEDS, is_LightingColorValue_R, is_LightingColorValue_G, is_LightingColorValue_B);
    break;
  case 1: /*Left*/
    AppRBG_LED.DeviceDriverSet_RBGLED_Color(3, is_LightingColorValue_R, is_LightingColorValue_G, is_LightingColorValue_B);
    break;
  case 2: /*Forward*/
    AppRBG_LED.DeviceDriverSet_RBGLED_Color(2, is_LightingColorValue_R, is_LightingColorValue_G, is_LightingColorValue_B);
    break;
  case 3: /*Right*/
    AppRBG_LED.DeviceDriverSet_RBGLED_Color(1, is_LightingColorValue_R, is_LightingColorValue_G, is_LightingColorValue_B);
    break;
  case 4: /*Back*/
    AppRBG_LED.DeviceDriverSet_RBGLED_Color(0, is_LightingColorValue_R, is_LightingColorValue_G, is_LightingColorValue_B);
    break;
  case 5: /*Middle*/
    AppRBG_LED.DeviceDriverSet_RBGLED_Color(4, is_LightingColorValue_R, is_LightingColorValue_G, is_LightingColorValue_B);
    break;
  default:
    AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
    break;
  }
}

/*RBG_LED set*/
void ApplicationFunctionSet::ApplicationFunctionSet_RGB(void)
{
  static unsigned long getAnalogue_time = 0;
  // Select the real indicator state below, without sending a black frame first.
  if (true == VoltageDetectionStatus) //Act on low power state？
  {
    if ((millis() - getAnalogue_time) > 3000)
    {
      getAnalogue_time = millis();
    }
  }
  unsigned long temp = millis() - getAnalogue_time;
  if (function_xxx((temp), 0, 500) && VoltageDetectionStatus == true)
  {
    switch (temp)
    {
    case /* constant-expression */ 0 ... 49:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Red);
      break;
    case /* constant-expression */ 50 ... 99:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
      break;
    case /* constant-expression */ 100 ... 149:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Red);
      break;
    case /* constant-expression */ 150 ... 199:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
      break;
    case /* constant-expression */ 200 ... 249:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Red);
      break;
    case /* constant-expression */ 250 ... 299:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Red);
      break;
    case /* constant-expression */ 300 ... 349:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
      break;
    case /* constant-expression */ 350 ... 399:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Red);
      break;
    case /* constant-expression */ 400 ... 449:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
      break;
    case /* constant-expression */ 450 ... 499:
      /* code */
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Red);
      break;
    default:
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
      break;
    }
  }
  else if (((function_xxx((temp), 500, 3000)) && VoltageDetectionStatus == true) || VoltageDetectionStatus == false)
  {
    if (lighting.active && !VoltageDetectionStatus) return; // independent custom RGB
    switch (Application_ConquerorCarxxx0.Functional_Mode) //Act on mode control sequence
    {
    case /* constant-expression */ Standby_mode:
      /* code */
      {
        if (VoltageDetectionStatus == true)
        {
          AppRBG_LED.DeviceDriverSet_RBGLED_Render(
              peripheral::standbyRed(temp) ? CRGB::Red : CRGB::Black);
        }
        else
        {
          static uint8_t setBrightness = 0;
          static boolean et = false;
          static unsigned long time = 0;

          if ((millis() - time) > 30)
          {
            time = millis();
            if (et == false)
            {
              setBrightness += 1;
              if (setBrightness == 80)
                et = true;
            }
            else if (et == true)
            {
              setBrightness -= 1;
              if (setBrightness == 1)
                et = false;
            }
          }

          FastLED.setBrightness(setBrightness);
          AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Violet);
        }
      }
      break;
    case /* constant-expression */ CMD_Programming_mode:
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
      break;
    case /* constant-expression */ TraceBased_mode:
      /* code */
      {
        AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Green);
      }
      break;
    case /* constant-expression */ ObstacleAvoidance_mode:
      /* code */
      {
        AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Yellow);
      }
      break;
    case /* constant-expression */ Follow_mode:
      /* code */
      {
        AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Blue);
      }
      break;
    case /* constant-expression */ Rocker_mode:
      /* code */
      {
        AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Violet);
      }
      break;
    default:
      AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
      break;
    }
  }
  else
  {
    AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
  }
}

/*Rocker control mode*/
void ApplicationFunctionSet::ApplicationFunctionSet_Rocker(void)
{
  if (Application_ConquerorCarxxx0.Functional_Mode == Rocker_mode)
  {
    ApplicationFunctionSet_ConquerorCarMotionControl(Application_ConquerorCarxxx0.Motion_Control /*direction*/, 255 /*speed*/);
  }
}

/*Line tracking mode*/
void ApplicationFunctionSet::ApplicationFunctionSet_Tracking(void)
{
  static boolean timestamp = true;
  static boolean BlindDetection = true;
  static unsigned long MotorRL_time = 0;
  if (Application_ConquerorCarxxx0.Functional_Mode == TraceBased_mode)
  {
    if (Car_LeaveTheGround == false) //Check if the car leaves the ground
    {
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
      return;
    }
    const int getAnaloguexxx_L = TrackingData_L;
    const int getAnaloguexxx_M = TrackingData_M;
    const int getAnaloguexxx_R = TrackingData_R;
#if _Test_print
    static unsigned long print_time = 0;
    if (millis() - print_time > 500)
    {
      print_time = millis();
      Serial.print("ITR20001_getAnaloguexxx_L=");
      Serial.println(getAnaloguexxx_L);
      Serial.print("ITR20001_getAnaloguexxx_M=");
      Serial.println(getAnaloguexxx_M);
      Serial.print("ITR20001_getAnaloguexxx_R=");
      Serial.println(getAnaloguexxx_R);
    }
#endif
    if (function_xxx(getAnaloguexxx_M, TrackingDetection_S, TrackingDetection_E))
    {
      /*Achieve straight and uniform speed movement*/
      ApplicationFunctionSet_ConquerorCarMotionControl(Forward, 200);
      timestamp = true;
      BlindDetection = true;
    }
    else if (function_xxx(getAnaloguexxx_R, TrackingDetection_S, TrackingDetection_E))
    {
      /*Turn right*/
      ApplicationFunctionSet_ConquerorCarMotionControl(Right, 200);
      timestamp = true;
      BlindDetection = true;
    }
    else if (function_xxx(getAnaloguexxx_L, TrackingDetection_S, TrackingDetection_E))
    {
      /*Turn left*/
      ApplicationFunctionSet_ConquerorCarMotionControl(Left, 200);
      timestamp = true;
      BlindDetection = true;
    }
    else //The car is not on the black line. execute Blind scan
    {
      if (timestamp == true) //acquire timestamp
      {
        timestamp = false;
        MotorRL_time = millis();
        ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
      }
      /*Blind Detection*/
      if ((function_xxx((millis() - MotorRL_time), 0, 200) || function_xxx((millis() - MotorRL_time), 1600, 2000)) && BlindDetection == true)
      {
        ApplicationFunctionSet_ConquerorCarMotionControl(Right, 250);
      }
      else if (((function_xxx((millis() - MotorRL_time), 200, 1600))) && BlindDetection == true)
      {
        ApplicationFunctionSet_ConquerorCarMotionControl(Left, 250);
      }
      else if ((function_xxx((millis() - MotorRL_time), 3000, 3500))) // Blind Detection ...s ?
      {
        BlindDetection = false;
        ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
      }
    }
  }
  else if (false == timestamp)
  {
    BlindDetection = true;
    timestamp = true;
    MotorRL_time = 0;
  }
}

/*
  Obstacle Avoidance Mode
*/
void ApplicationFunctionSet::ApplicationFunctionSet_Obstacle(void)
{
  static bool waitingForEcho = false;
  static bool modeActive = false;
  static unsigned long timestamp = 0;
  static bool en = false;
  static uint8_t en_ULTRASONIC_Get = 0;
  static uint8_t is_ULTRASONIC_Get = 1;
  if (Application_ConquerorCarxxx0.Functional_Mode == ObstacleAvoidance_mode)
  {
    if (!modeActive) {
      modeActive = true;
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    }
    if (Car_LeaveTheGround == false) //Check if the car leaves the ground
    {
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
      en = false;
      waitingForEcho = false;
      AppULTRASONIC.Start(200);
      return;
    }
    else
    {
      if (!AppULTRASONIC.DistanceValid()) {
        // An absent or stale sample never licenses movement. Keep scheduling
        // the ordinary measurements so the cache can recover without blocking.
        ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
        en = false;
      }
      if (is_ULTRASONIC_Get != en_ULTRASONIC_Get || en == false)
      {
        if (en != false)
        { //In order to acquire a accurate data from the ultrasonic sensor, the device should keep still.(Stop the left and right movement when the ultrasonic sensor works)
          ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
        }
        if (!waitingForEcho) {
          waitingForEcho = AppULTRASONIC.Start(60);
          return;
        }
        if (AppULTRASONIC.Pending()) return;
        waitingForEcho = false;
        if (!AppULTRASONIC.DistanceValid()) return; // already stopped above
        UltrasoundData_cm = AppULTRASONIC.Distance();
        en_ULTRASONIC_Get = is_ULTRASONIC_Get;
      } else {
        AppULTRASONIC.Start(200); // keep N21 telemetry fresh between checks
      }
#if _Test_print
      Serial.print("UltrasoundData_cm=");
      Serial.println(UltrasoundData_cm);
#endif
      {
        if (function_xxx(UltrasoundData_cm, 0, ObstacleDetection)) //Is there an obstacle ObstacleDetection cm ahead?
        {
          //acquire timestamp
          if (en == false || millis() - timestamp > 2400) // EXPLORER: must match the end of the cascade below
          {
            en = true;
            timestamp = millis();
          }
          // EXPLORER turn timing 2026-07-20: middle-ground durations (R400 / L600 / R400 / back450 / L250),
          // measures 100ms, pivot speed 250. Big enough to clear a wall, tamed so it does not pirouette.
          // Timeline (ms since obstacle seen): R 0-400 | check 400-500 | L 500-1100 | check 1100-1200 |
          //   R 1200-1600 | back 1600-2050 | L 2050-2300 | check 2300-2400 | then loop.
          if (function_xxx((millis() - timestamp), 0, 400)) //-
          {
            is_ULTRASONIC_Get = 1;
            ApplicationFunctionSet_ConquerorCarMotionControl(Right, ObstacleTurnSpeed);
          }
          else if (function_xxx((millis() - timestamp), 400, 500))
          {
            is_ULTRASONIC_Get = 2;
          }
          else if (function_xxx((millis() - timestamp), 500, 1100)) //+
          {
            ApplicationFunctionSet_ConquerorCarMotionControl(Left, ObstacleTurnSpeed);
          }
          else if (function_xxx((millis() - timestamp), 1100, 1200))
          {
            is_ULTRASONIC_Get = 3;
          }
          else if (function_xxx((millis() - timestamp), 1200, 1600)) //0
          {
            ApplicationFunctionSet_ConquerorCarMotionControl(Right, ObstacleTurnSpeed);
          }
          else if (function_xxx((millis() - timestamp), 1600, 2050)) //
          {
            ApplicationFunctionSet_ConquerorCarMotionControl(Backward, 250);
          }
          else if (function_xxx((millis() - timestamp), 2050, 2300)) //0
          {
            ApplicationFunctionSet_ConquerorCarMotionControl(Left, ObstacleTurnSpeed);
          }
          else if (function_xxx((millis() - timestamp), 2300, 2400)) //0
          {
            is_ULTRASONIC_Get = 4;
          }
        }
        else //If there is no obstacle within ObstacleDetection cm ahead, keep moving forward
        {
          ApplicationFunctionSet_ConquerorCarMotionControl(Forward, 250);
          en = false;
        }
      }
    }
  } else {
    waitingForEcho = false;
    modeActive = false;
    en = false;
    en_ULTRASONIC_Get = 0;
    is_ULTRASONIC_Get = 1;
  }
}

/*
  Following mode：
*/
void ApplicationFunctionSet::ApplicationFunctionSet_Follow(void)
{
  static bool en = false;
  static unsigned long timestamp = 0;
  if (Application_ConquerorCarxxx0.Functional_Mode == Follow_mode)
  {
    if (Car_LeaveTheGround == false || !AppULTRASONIC.DistanceValid())
    {
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
      en = false;
      return;
    }
    else
    {
      UltrasoundData_cm = AppULTRASONIC.Distance();
#if _Test_print
      Serial.print("UltrasoundData_cm=");
      Serial.println(UltrasoundData_cm);
#endif

      if (function_xxx(UltrasoundData_cm, 0, FollowDetection)) //within FollowDetection cm ahead? (decoupled from obstacle-avoidance)
      {
        //Keep moving forward
        ApplicationFunctionSet_ConquerorCarMotionControl(Forward, 250);
        en = false;
      }
      else
      {
        //acquire timestamp
        if (en == false)
        {
          en = true;
          timestamp = millis();
        }
        if (function_xxx((millis() - timestamp), 0, 500) || function_xxx((millis() - timestamp), 1000, 1500) || function_xxx((millis() - timestamp), 2000, 2500) || function_xxx((millis() - timestamp), 3000, 3500)) //
        {
          ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
        }
        else if (function_xxx((millis() - timestamp), 500, 1000)) //-
        {
          ApplicationFunctionSet_ConquerorCarMotionControl(Right, 255);
        }
        else if (function_xxx((millis() - timestamp), 1500, 2000) || function_xxx((millis() - timestamp), 2500, 3000)) //+
        {
          ApplicationFunctionSet_ConquerorCarMotionControl(Left, 255);
        }
        else if (function_xxx((millis() - timestamp), 3500, 4000)) //+
        {
          ApplicationFunctionSet_ConquerorCarMotionControl(Right, 255);
        }
        else // The original search ends stopped, even if a loop was delayed.
        {
          ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
        }
      }
    }
  } else {
    // A previous search timer must not survive leaving this mode.
    en = false;
  }
}
/*Servo motor control*/
void ApplicationFunctionSet::ApplicationFunctionSet_Servo(uint8_t Set_Servo)
{
  AppServo.DeviceDriverSet_Servo_nudge(Set_Servo);
}

void ApplicationFunctionSet::CameraTick()
{
  AppServo.DeviceDriverSet_Servo_Update();
}
/*Standby mode*/
void ApplicationFunctionSet::ApplicationFunctionSet_Standby(void)
{
  static bool is_ED = true;
  static uint8_t cout = 0;
  if (Application_ConquerorCarxxx0.Functional_Mode == Standby_mode)
  {
    ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    if (true == is_ED) //Used to zero yaw raw data(Make sure the car is placed on a stationary surface!)
    {
      static unsigned long timestamp; //acquire timestamp
      if (millis() - timestamp > 20)
      {
        timestamp = millis();
        if (Car_LeaveTheGround)
        {
          cout += 1;
        }
        else
        {
          cout = 0;
        }
        if (cout > 10)
        {
          is_ED = false;
          AppMPU6050getdata.RequestCalibration();
        }
      }
    }
  }
}

/* 
--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
 * Begin:CMD
 * Graphical programming and command control module
 $ Elegoo & Conqueror & 2020-06
*/

void ApplicationFunctionSet::CMD_inspect_xxx0(void)
{
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_inspect)
  {
    Serial.println("CMD_inspect");
    delay(100);
  }
}
/*
  N1:command
  CMD mode：Car receive the control commands from the APP<motor control command>,perform unidirectional drive of the motor
  Input parameters:     uint8_t CMD_is_MotorSelection,  Motor selection  1left motor  2right motor  0both motors
                        uint8_t CMD_is_MotorDirection,  rotation direction selection  1forward  2backward  0stop
                        uint8_t CMD_is_MotorSpeed,      motor speed  0-250
  No time limited
*/
void ApplicationFunctionSet::CMD_MotorControl_xxx0(uint8_t is_MotorSelection, uint8_t is_MotorDirection, uint8_t is_MotorSpeed)
{
  static boolean MotorControl = false;
  static uint8_t is_MotorSpeed_A = 0;
  static uint8_t is_MotorSpeed_B = 0;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_MotorControl)
  {
    MotorControl = true;
    if (0 == is_MotorDirection)
    {
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    }
    else
    {
      switch (is_MotorSelection) //motor selection
      {
      case 0:
      {
        is_MotorSpeed_A = is_MotorSpeed;
        is_MotorSpeed_B = is_MotorSpeed;
        if (1 == is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_just, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_just, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else if (2 == is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_back, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_back, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else
        {
          return;
        }
      }
      break;
      case 1:
      {
        is_MotorSpeed_A = is_MotorSpeed;
        if (1 == is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_just, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_void, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else if (2 == is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_back, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_void, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else
        {
          return;
        }
      }
      break;
      case 2:
      {
        is_MotorSpeed_B = is_MotorSpeed;
        if (1 == is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_void, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_just, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else if (2 == is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_void, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_back, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else
        {
          return;
        }
      }
      break;
      default:
        break;
      }
    }
  }
  else
  {
    if (MotorControl == true)
    {
      MotorControl = false;
      is_MotorSpeed_A = 0;
      is_MotorSpeed_B = 0;
    }
  }
}
void ApplicationFunctionSet::CMD_MotorControl_xxx0(void)
{
  static boolean MotorControl = false;
  static uint8_t is_MotorSpeed_A = 0;
  static uint8_t is_MotorSpeed_B = 0;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_MotorControl)
  {
    MotorControl = true;
    if (0 == CMD_is_MotorDirection)
    {
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    }
    else
    {
      switch (CMD_is_MotorSelection) //motor selection
      {
      case 0:
      {
        is_MotorSpeed_A = CMD_is_MotorSpeed;
        is_MotorSpeed_B = CMD_is_MotorSpeed;
        if (1 == CMD_is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_just, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_just, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else if (2 == CMD_is_MotorDirection)
        { //turn backward
          setMotor(/*direction_A*/ direction_back, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_back, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else
        {
          return;
        }
      }
      break;
      case 1:
      {
        is_MotorSpeed_A = CMD_is_MotorSpeed;
        if (1 == CMD_is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_just, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_void, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else if (2 == CMD_is_MotorDirection)
        { //turn backward
          setMotor(/*direction_A*/ direction_back, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_void, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else
        {
          return;
        }
      }
      break;
      case 2:
      {
        is_MotorSpeed_B = CMD_is_MotorSpeed;
        if (1 == CMD_is_MotorDirection)
        { //turn forward
          setMotor(/*direction_A*/ direction_void, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_just, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else if (2 == CMD_is_MotorDirection)
        { //turn backward
          setMotor(/*direction_A*/ direction_void, /*speed_A*/ is_MotorSpeed_A,
                                                 /*direction_B*/ direction_back, /*speed_B*/ is_MotorSpeed_B,
                                                 /*controlED*/ control_enable); //Motor control
        }
        else
        {
          return;
        }
      }
      break;
      default:
        break;
      }
    }
  }
  else
  {
    if (MotorControl == true)
    {
      MotorControl = false;
      is_MotorSpeed_A = 0;
      is_MotorSpeed_B = 0;
    }
  }
}

static void CMD_CarControl(uint8_t is_CarDirection, uint8_t is_CarSpeed)
{
  switch (is_CarDirection)
  {
  case 1: 
    ApplicationFunctionSet_ConquerorCarMotionControl(Left, is_CarSpeed);
    break;
  case 2: 
    ApplicationFunctionSet_ConquerorCarMotionControl(Right, is_CarSpeed);
    break;
  case 3: /*movement direction mode forward*/
    ApplicationFunctionSet_ConquerorCarMotionControl(Forward, is_CarSpeed);
    break;
  case 4: /*movement direction mode backward*/
    ApplicationFunctionSet_ConquerorCarMotionControl(Backward, is_CarSpeed);
    break;
  default:
    break;
  }
}
/*
  N2：command
  CMD mode：Receive the control commands from the APP,perform movement direction and speed control of the car
  Time limited
*/
void ApplicationFunctionSet::CMD_CarControlTimeLimit_xxx0(uint8_t is_CarDirection, uint8_t is_CarSpeed, uint32_t is_Timer)
{
  static boolean CarControl = false;
  static boolean CarControl_TE = false; //Time stamp
  static boolean CarControl_return = false;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_CarControl_TimeLimit) //enter time-limited control mode
  {
    CarControl = true;
    if (is_Timer != 0) //#1 if the pre-set time is not ... (zero)
    {
      if ((millis() - Application_ConquerorCarxxx0.CMD_CarControl_Millis) > (is_Timer)) //check the timestamp
      {
        CarControl_TE = true;
        ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);

        Application_ConquerorCarxxx0.Functional_Mode = CMD_Programming_mode; /*set mode to programming mode<Waiting for the next set of control commands>*/
        if (CarControl_return == false)
        {

#if _is_print
          Serial.print('{'); Serial.print(timedDriveAckTag); Serial.print("_ok}");
#endif
          timedDriveAckTag.remove(0);
          CarControl_return = true;
        }
      }
      else
      {
        CarControl_TE = false; //There still has time left
        CarControl_return = false;
      }
    }
    if (CarControl_TE == false)
    {
      CMD_CarControl(is_CarDirection, is_CarSpeed);
    }
  }
  else
  {
    if (CarControl == true)
    {
      CarControl_return = false;
      CarControl = false;
      Application_ConquerorCarxxx0.CMD_CarControl_Millis = 0;
    }
  }
}

void ApplicationFunctionSet::CMD_CarControlTimeLimit_xxx0(void)
{
  static boolean CarControl = false;
  static boolean CarControl_TE = false; //Time stamp
  static boolean CarControl_return = false;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_CarControl_TimeLimit) //enter time-limited control mode
  {
    CarControl = true;
    if (CMD_is_CarTimer != 0) //#1 if the pre-set time is not ... (zero)
    {
      if ((millis() - Application_ConquerorCarxxx0.CMD_CarControl_Millis) > (CMD_is_CarTimer)) //check the timestamp
      {
        CarControl_TE = true;
        ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);

        Application_ConquerorCarxxx0.Functional_Mode = CMD_Programming_mode; /*set mode to programming mode<Waiting for the next set of control commands>*/
        if (CarControl_return == false)
        {

#if _is_print
          Serial.print('{'); Serial.print(timedDriveAckTag); Serial.print("_ok}");
#endif
          timedDriveAckTag.remove(0);
          CarControl_return = true;
        }
      }
      else
      {
        CarControl_TE = false; //There still has time left
        CarControl_return = false;
      }
    }
    if (CarControl_TE == false)
    {
      CMD_CarControl(CMD_is_CarDirection, CMD_is_CarSpeed);
    }
  }
  else
  {
    if (CarControl == true)
    {
      CarControl_return = false;
      CarControl = false;
      Application_ConquerorCarxxx0.CMD_CarControl_Millis = 0;
    }
  }
}
/*
  N3 command
  CMD mode：Receive the control commands from the APP,perform movement direction and speed control of the car
  No time limited
*/
void ApplicationFunctionSet::CMD_CarControlNoTimeLimit_xxx0(uint8_t is_CarDirection, uint8_t is_CarSpeed)
{
  static boolean CarControl = false;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_CarControl_NoTimeLimit) //enter no time-limited control mode
  {
    CarControl = true;
    CMD_CarControl(is_CarDirection, is_CarSpeed);
  }
  else
  {
    if (CarControl == true)
    {
      CarControl = false;
    }
  }
}
void ApplicationFunctionSet::CMD_CarControlNoTimeLimit_xxx0(void)
{
  static boolean CarControl = false;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_CarControl_NoTimeLimit) //enter no time-limited control mode
  {
    CarControl = true;
    CMD_CarControl(CMD_is_CarDirection, CMD_is_CarSpeed);
  }
  else
  {
    if (CarControl == true)
    {
      CarControl = false;
    }
  }
}

/*
  N4 command
  CMD mode：movement mode<motor control>
  Receive the control commands from the APP,perform motion control of the left and right motors
*/
void ApplicationFunctionSet::CMD_MotorControlSpeed_xxx0(uint8_t is_Speed_L, uint8_t is_Speed_R)
{
  static boolean MotorControl = false;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_MotorControl_Speed)
  {
    MotorControl = true;
    if (is_Speed_L == 0 && is_Speed_R == 0)
    {
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    }
    else
    {
      setMotor(/*direction_A*/ direction_just, /*speed_A*/ is_Speed_L,
                                             /*direction_B*/ direction_just, /*speed_B*/ is_Speed_R,
                                             /*controlED*/ control_enable); //Motor control
    }
  }
  else
  {
    if (MotorControl == true)
    {
      MotorControl = false;
    }
  }
}
void ApplicationFunctionSet::CMD_MotorControlSpeed_xxx0(void)
{
  static boolean MotorControl = false;
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_MotorControl_Speed)
  {
    MotorControl = true;
    if (CMD_is_MotorSpeed_L == 0 && CMD_is_MotorSpeed_R == 0)
    {
      ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    }
    else
    {
      setMotor(/*direction_A*/ direction_just, /*speed_A*/ CMD_is_MotorSpeed_L,
                                             /*direction_B*/ direction_just, /*speed_B*/ CMD_is_MotorSpeed_R,
                                             /*controlED*/ control_enable); //Motor control
    }
  }
  else
  {
    if (MotorControl == true)
    {
      MotorControl = false;
    }
  }
}

/*
  N5:command
  CMD mode：<servo motor control>
*/
void ApplicationFunctionSet::CMD_ServoControl_xxx0(void)
{
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_ServoControl)
  {
    AppServo.DeviceDriverSet_Servo_controls(/*uint8_t Servo*/ CMD_is_Servo, /*unsigned int Position_angle*/ CMD_is_Servo_angle);
    Application_ConquerorCarxxx0.Functional_Mode = CMD_Programming_mode; /*set mode to programming mode<Waiting for the next set of control commands>*/
  }
}
// N7/N8: render and expire an independent RGB request, without modifying
// the drive mode, motor/camera targets or the remote-motion lease.
void ApplicationFunctionSet::LightingTick()
{
  if (lighting.expire(millis()))
  {
    if (!VoltageDetectionStatus) AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
#if _is_print
    Serial.print('{'); Serial.print(lightingAckTag); Serial.print("_ok}");
#endif
    lightingAckTag.remove(0);
  }
  else if (lighting.active && !VoltageDetectionStatus)
  {
    FastLED.setBrightness(CMD_is_FastLED_setBrightness);
    CMD_Lighting(lighting.sequence, lighting.red, lighting.green, lighting.blue);
  }
}

/*
  N100/N110:command
  CMD mode：Clear all functions
*/
void ApplicationFunctionSet::CMD_ClearAllFunctions_xxx0(void)
{
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_ClearAllFunctions_Standby_mode) //Command:N100 Clear all functions to enter standby mode
  {
    AppServo.DeviceDriverSet_Servo_stopDirectional();
    lighting.clear();
    lightingAckTag.remove(0);
    timedDriveAckTag.remove(0);
    remoteLease.clear();
    ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
    Application_ConquerorCarxxx0.Motion_Control = stop_it;
    Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
  }
  if (Application_ConquerorCarxxx0.Functional_Mode == CMD_ClearAllFunctions_Programming_mode) //Command:N110 Clear all functions and enter programming mode
  {
    AppServo.DeviceDriverSet_Servo_stopDirectional();
    lighting.clear();
    lightingAckTag.remove(0);
    timedDriveAckTag.remove(0);
    remoteLease.clear();
    ApplicationFunctionSet_ConquerorCarMotionControl(stop_it, 0);
    AppRBG_LED.DeviceDriverSet_RBGLED_Render(CRGB::Black);
    Application_ConquerorCarxxx0.Motion_Control = stop_it;
    Application_ConquerorCarxxx0.Functional_Mode = CMD_Programming_mode;
  }
}

/*
  N21:command
  CMD mode：The ultrasonic module receives and feeds back the status and ranging data according to the control command of APP terminal.
  Input：
*/
void ApplicationFunctionSet::CMD_UltrasoundModuleStatus_xxx0(uint8_t is_get)
{
  const uint16_t distance = AppULTRASONIC.Distance();
  const bool obstacleDetected = function_xxx(distance, 0, ObstacleDetection);
  if (1 == is_get) //ultrasonic sensor  is_get Start     true：has obstacle / false: no obstable
  {
    if (obstacleDetected)
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_true}");
#endif
    }
    else
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_false}");
#endif
    }
  }
  else if (2 == is_get) //ultrasonic sensor is_get data
  {
#if _is_print
    Serial.print('{'); Serial.print(CommandSerialNumber); Serial.print('_');
    Serial.print(distance); Serial.print('}');
#endif
  }
}
/*
  N22:command
  CMD mode：Tracking module receives and feeds back tracing status and data according to the control command of APP terminal
  Input：
*/
void ApplicationFunctionSet::CMD_TraceModuleStatus_xxx0(uint8_t is_get)
{
  if (0 == is_get) /*Get left IR sensor status*/
  {
#if _is_print
    Serial.print('{'); Serial.print(CommandSerialNumber); Serial.print('_');
    Serial.print(TrackingData_L); Serial.print('}');
#endif
    /*
    if (true == TrackingDetectionStatus_L)
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_true}");
#endif
    }
    else
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_false}");
#endif
    }*/
  }
  else if (1 == is_get) /*Get middle IR sensor status*/
  {
#if _is_print
    Serial.print('{'); Serial.print(CommandSerialNumber); Serial.print('_');
    Serial.print(TrackingData_M); Serial.print('}');
#endif
    /*    if (true == TrackingDetectionStatus_M)
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_true}");
#endif
    }
    else
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_false}");
#endif
    }*/
  }
  else if (2 == is_get) /*Get right IR sensor status*/
  {
#if _is_print
    Serial.print('{'); Serial.print(CommandSerialNumber); Serial.print('_');
    Serial.print(TrackingData_R); Serial.print('}');
#endif

    /*  if (true == TrackingDetectionStatus_R)
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_true}");
#endif
    }
    else
    {
#if _is_print
      Serial.print('{' + CommandSerialNumber + "_false}");
#endif
    }
    */
  }
}

/* 
 * End:CMD
 * Graphical programming and command control module
 $ Elegoo & Conqueror & 2020-06
 --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------


/*Key command*/
void ApplicationFunctionSet::ApplicationFunctionSet_KeyCommand(void)
{
  uint8_t get_keyValue;
  static uint8_t temp_keyValue = keyValue_Max;
  AppKey.DeviceDriverSet_key_Get(&get_keyValue);

  if (temp_keyValue != get_keyValue)
  {
    temp_keyValue = get_keyValue;
    switch (get_keyValue)
    {
    case /* constant-expression */ 1:
      /* code */
      Application_ConquerorCarxxx0.Functional_Mode = TraceBased_mode;
      break;
    case /* constant-expression */ 2:
      /* code */
      Application_ConquerorCarxxx0.Functional_Mode = ObstacleAvoidance_mode;
      break;
    case /* constant-expression */ 3:
      /* code */
      Application_ConquerorCarxxx0.Functional_Mode = Follow_mode;
      break;
    case /* constant-expression */ 4:
      /* code */
      Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
      break;
    default:

      break;
    }
  }
}
/*Data analysis on serial port*/
void ApplicationFunctionSet::ApplicationFunctionSet_SerialPortDataAnalysis(void)
{
  static char SerialPortData[96];
  static uint8_t used = 0;
  bool complete = false;
  while (Serial.available() > 0) {
    const char c = Serial.read();
    if (c == '{') { used = 0; SerialPortData[used++] = c; }
    else if (used && used < sizeof(SerialPortData)-1) {
      SerialPortData[used++] = c;
      if (c == '}') { complete = true; break; }
    } else { used = 0; }
  }
  if (complete)
  {
    SerialPortData[used] = 0;
    used = 0;
    RemoteSafetyTick();
#if _Test_print
    Serial.println(SerialPortData);
#endif

    // if (true == SerialPortData.equals("{f}") || true == SerialPortData.equals("{b}") || true == SerialPortData.equals("{l}") || true == SerialPortData.equals("{r}"))
    // {
    //   Serial.print(SerialPortData);
    //   SerialPortData = "";
    //   return;
    // }
    // if (true == SerialPortData.equals("{Factory}") || true == SerialPortData.equals("{WA_NO}") || true == SerialPortData.equals("{WA_OK}")) 
    // {
    //   SerialPortData = "";
    //   return;
    // }
    StaticJsonDocument<200> doc;                                       //Declare a JsonDocument object
    DeserializationError error = deserializeJson(doc, SerialPortData); //Deserialize JSON data from the serial data buffer
    if (error)
    {
      //Serial.println("error:deserializeJson");
      return;
    }
    else if (!error) //Check if the deserialization is successful
    {
      int control_mode_N = doc["N"];
      const char *temp = doc["H"];
      CommandSerialNumber = temp ? temp : "t"; //Get the serial number of the new command

      /*Please view the following code blocks in conjunction with the Communication protocol for Smart Robot Car.pdf*/
      switch (control_mode_N)
      {
      case 1: /*<Command：N 1> motor control mode */
        remoteLease.arm(millis());
        Application_ConquerorCarxxx0.Functional_Mode = CMD_MotorControl;
        CMD_is_MotorSelection = doc["D1"];
        CMD_is_MotorSpeed = doc["D2"];
        CMD_is_MotorDirection = doc["D3"];

#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 2:                                                                    /*<Command：N 2> */
        remoteLease.arm(millis());
        Application_ConquerorCarxxx0.Functional_Mode = CMD_CarControl_TimeLimit; /*Car movement direction and speed control：Time limited mode*/
        CMD_is_CarDirection = doc["D1"];
        CMD_is_CarSpeed = doc["D2"];
        CMD_is_CarTimer = doc["T"];
        if (CMD_is_CarTimer) timedDriveAckTag = CommandSerialNumber;
        else timedDriveAckTag.remove(0);
        Application_ConquerorCarxxx0.CMD_CarControl_Millis = millis();
#if _is_print
        //Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 3:                                                                      /*<Command：N 3> */
        remoteLease.arm(millis());
        Application_ConquerorCarxxx0.Functional_Mode = CMD_CarControl_NoTimeLimit; /*Car movement direction and speed control：No time limited mode*/
        CMD_is_CarDirection = doc["D1"];
        CMD_is_CarSpeed = doc["D2"];
#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 4:                                                                  /*<Command：N 4> */
        remoteLease.arm(millis());
        Application_ConquerorCarxxx0.Functional_Mode = CMD_MotorControl_Speed; /*motor control:Control motor speed mode*/
        CMD_is_MotorSpeed_L = doc["D1"];
        CMD_is_MotorSpeed_R = doc["D2"];
#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 5: // Change camera servo without taking the motor out of its current mode.
        if (!doc["D1"].is<int>() || !doc["D2"].is<int>() ||
            doc["D1"].as<int>() < 1 || doc["D1"].as<int>() > 3) break;
        AppServo.DeviceDriverSet_Servo_controls(doc["D1"].as<int>(), doc["D2"].as<int>());
#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 7: // Timed RGB request; no motion mode change.
      {
        const uint32_t duration = doc["T"];
        lighting.request(doc["D1"], doc["D2"], doc["D3"], doc["D4"], millis(), duration);
        if (duration) lightingAckTag = CommandSerialNumber;
        else lightingAckTag.remove(0);
      }
        break;

      case 8: // Persistent RGB request until replaced or explicitly cleared.
        lighting.request(doc["D1"], doc["D2"], doc["D3"], doc["D4"], millis(), 0);
        lightingAckTag.remove(0);
#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 21: /*<Command：N 21>：ultrasonic sensor: detect obstacle distance */
        CMD_UltrasoundModuleStatus_xxx0(doc["D1"]);
#if _is_print
        //Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 22: /*<Command：N 22>：IR sensor：for line tracking mode */
        CMD_TraceModuleStatus_xxx0(doc["D1"]);
#if _is_print
        //Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 23: /*<Command：N 23>：Check if the car leaves the ground */
        if (true == Car_LeaveTheGround)
        {
#if _is_print
          Serial.print('{' + CommandSerialNumber + "_false}");
#endif
        }
        else if (false == Car_LeaveTheGround)
        {
#if _is_print
          Serial.print('{' + CommandSerialNumber + "_true}");
#endif
        }
        break;

      case 110:                                                                                /*<Command：N 110>*/
        Application_ConquerorCarxxx0.Functional_Mode = CMD_ClearAllFunctions_Programming_mode; /*Clear all function:Enter programming mode*/

#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 121: // Explicit pilot keepalive. Never restarts a stopped/expired drive.
        remoteLease.refresh(millis());
        break;

      case 120: /*<Command：N 120> :independent tank drive (custom). Sets BOTH motors in one atomic call so per-track control never fights the shared TB6612 STBY. D1 = A speed(0-255), D2 = A dir(0 stop/1 fwd/2 back), D3 = B speed, D4 = B dir. A = right track, B = left track (both dir 1 = robot forward).*/
      {
        int as = doc["D1"], ad = doc["D2"], bs = doc["D3"], bd = doc["D4"];
        if (as < 0 || as > 255 || bs < 0 || bs > 255 ||
            ad < 0 || ad > 2 || bd < 0 || bd > 2) {
          remoteLease.clear();
          setMotor(direction_just, 0, direction_just, 0, control_disable);
          Application_ConquerorCarxxx0.Functional_Mode = CMD_ClearAllFunctions_Standby_mode;
          break;
        }
        remoteLease.arm(millis());
        Application_ConquerorCarxxx0.Functional_Mode = CMD_TankDrive;
        uint8_t tank_a_speed = as, tank_a_dir = ad, tank_b_speed = bs, tank_b_dir = bd;
        if (tank_a_dir == 0) tank_a_speed = 0; /*dir 0 = stop that track (PWM 0)*/
        if (tank_b_dir == 0) tank_b_speed = 0;
        if (tank_a_speed == 0 && tank_b_speed == 0) {
          remoteLease.clear();
          Application_ConquerorCarxxx0.Motion_Control = stop_it;
          Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
          setMotor(direction_just, 0, direction_just, 0, control_disable);
          break;
        }
        // Optional per-command gyro assistance. Missing, zero or any value
        // other than integer 1 is off. Equal tracks alone are never opt-in.
        const bool gyroRequested = HeadingAssist::optInFlag(doc["G"]);
        setMotor(
            /*direction_A*/ (tank_a_dir == 2) ? direction_back : direction_just, /*speed_A*/ tank_a_speed,
            /*direction_B*/ (tank_b_dir == 2) ? direction_back : direction_just, /*speed_B*/ tank_b_speed,
            /*controlED*/ control_enable, gyroRequested);
#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
      }
      break;
      case 122: // Explicit manual forward/turn intent; no velocity units.
      {
        int16_t f = 0, t = 0;
        const bool typed = manual_wire::readBoundedInt(doc["D1"], -manual_motion::Scale, manual_motion::Scale, f) &&
                           manual_wire::readBoundedInt(doc["D2"], -manual_motion::Scale, manual_motion::Scale, t);
        if (!typed || manual_motion::neutral(f, t)) {
          // Direct UART neutral follows the same immediate STOP path as N120.
          remoteLease.clear();
          Application_ConquerorCarxxx0.Motion_Control = stop_it;
          Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
          setMotor(direction_just, 0, direction_just, 0, control_disable);
          break;
        }
        const auto tracks = manual_motion::mix(f, t);
        remoteLease.arm(millis());
        Application_ConquerorCarxxx0.Functional_Mode = CMD_ArcadeDrive;
        const bool gyroRequested = manual_motion::straight(f, t) &&
                                   HeadingAssist::optInFlag(doc["G"]);
        setMotor(tracks.a >= 0, uint8_t(manual_motion::magnitude(tracks.a)),
                 tracks.b >= 0, uint8_t(manual_motion::magnitude(tracks.b)),
                 control_enable, gyroRequested);
#if _is_print
        Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
      }
      break;
      case 123: // Manual camera direction, independent of drive/motor lease.
      {
        int16_t p = 0, t = 0;
        if (manual_wire::readBoundedInt(doc["D1"], -1, 1, p) &&
            manual_wire::readBoundedInt(doc["D2"], -1, 1, t))
          AppServo.DeviceDriverSet_Servo_manual(p, t);
        // No per-renewal UART reply: existing N5 retains its tagged response.
        break;
      }
      case 100:                                                                            /*<Command：N 100> */
        remoteLease.clear();
        setMotor(direction_just, 0, direction_just, 0, control_disable);
        Application_ConquerorCarxxx0.Functional_Mode = CMD_ClearAllFunctions_Standby_mode; /*Clear all function:Enter standby mode*/
#if _is_print
        Serial.print("{ok}");
        //Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      case 101: /*<Command：N 101> :remote control to switch the car mode*/
        if (doc["D1"] == 1 || doc["D1"] == 2 || doc["D1"] == 3) remoteLease.arm(millis());
        else break;
        if (1 == doc["D1"])
        {
          Application_ConquerorCarxxx0.Functional_Mode = TraceBased_mode;
        }
        else if (2 == doc["D1"])
        {
          Application_ConquerorCarxxx0.Functional_Mode = ObstacleAvoidance_mode;
        }
        else if (3 == doc["D1"])
        {
          Application_ConquerorCarxxx0.Functional_Mode = Follow_mode;
        }

#if _is_print
        // Serial.print('{' + CommandSerialNumber + "_ok}");
        Serial.print("{ok}");
#endif
        break;

      case 105: /*<Command：N 105> :FastLED brightness adjustment control command*/
        if (1 == doc["D1"] && (CMD_is_FastLED_setBrightness < 250))
        {
          CMD_is_FastLED_setBrightness += 5;
        }
        else if (2 == doc["D1"] && (CMD_is_FastLED_setBrightness > 0))
        {
          CMD_is_FastLED_setBrightness -= 5;
        }
        FastLED.setBrightness(CMD_is_FastLED_setBrightness);

#if _Test_print
        //Serial.print('{' + CommandSerialNumber + "_ok}");
        Serial.print("{ok}");
#endif
        break;

      case 106: /*<Command：N 106> :/*Servo motor control*/
      {
        uint8_t temp_Set_Servo = doc["D1"];
        if (temp_Set_Servo > 5 || temp_Set_Servo < 1)
          return;
        ApplicationFunctionSet_Servo(temp_Set_Servo);
      }

#if _is_print
      //Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
      break;
      case 102: /*<Command：N 102> :Rocker control mode command*/
        Application_ConquerorCarxxx0.Functional_Mode = Rocker_mode;
        Rocker_temp = doc["D1"];
        if (Rocker_temp >= 1 && Rocker_temp <= 8) remoteLease.arm(millis());
        else { remoteLease.clear(); setMotor(direction_just, 0, direction_just, 0, control_disable); }
        switch (Rocker_temp)
        {
        case 1:
          Application_ConquerorCarxxx0.Motion_Control = Forward;
          break;
        case 2:
          Application_ConquerorCarxxx0.Motion_Control = Backward;
          break;
        case 3:
          Application_ConquerorCarxxx0.Motion_Control = Left;
          break;
        case 4:
          Application_ConquerorCarxxx0.Motion_Control = Right;
          break;
        case 5:
          Application_ConquerorCarxxx0.Motion_Control = LeftForward;
          break;
        case 6:
          Application_ConquerorCarxxx0.Motion_Control = LeftBackward;
          break;
        case 7:
          Application_ConquerorCarxxx0.Motion_Control = RightForward;
          break;
        case 8:
          Application_ConquerorCarxxx0.Motion_Control = RightBackward;
          break;
        case 9:
          Application_ConquerorCarxxx0.Motion_Control = stop_it;
          break;
        default:
          Application_ConquerorCarxxx0.Motion_Control = stop_it;
          break;
        }
#if _is_print
        // Serial.print('{' + CommandSerialNumber + "_ok}");
#endif
        break;

      default:
        break;
      }
    }
  }
}
