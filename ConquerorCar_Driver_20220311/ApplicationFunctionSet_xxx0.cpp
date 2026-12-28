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

#include "UartLink.h"
#include "MPU6050_getdata.h"
#include "RemoteLease.h"
#include "LightingState.h"
#include "ManualDriveRamp.h"
#include "ManualMotionIntent.h"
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
// Ids of the requests whose completion is still to be acknowledged.
static uint8_t lightingAckId, timedDriveAckId;

// The ESP32 turns these messages back into the public text replies.
static void sendMessage(const uint8_t *body, uint8_t length)
{
  uint8_t wire[uart_frame::MaxWire];
  Serial.write(wire, uart_frame::encode(body, length, wire));
}
static void sendPlain(uint8_t op)
{
  UartPlain m = {UARTPROTOCOL_VERSION, op};
  uint8_t body[BYTES_LENGTH_UART_PLAIN];
  EncodeUartPlain(&m, body);
  sendMessage(body, sizeof(body));
}
static void sendReply(uint8_t op, uint8_t id)
{
  UartTagged m = {UARTPROTOCOL_VERSION, op, id};
  uint8_t body[BYTES_LENGTH_UART_TAGGED];
  EncodeUartTagged(&m, body);
  sendMessage(body, sizeof(body));
}
static void sendValue(uint8_t id, uint16_t value)
{
  UartValue m = {UARTPROTOCOL_VERSION, UART_OP_VALUE, id, value};
  uint8_t body[BYTES_LENGTH_UART_VALUE];
  EncodeUartValue(&m, body);
  sendMessage(body, sizeof(body));
}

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
          sendReply(UART_OP_OK, timedDriveAckId);
#endif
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
          sendReply(UART_OP_OK, timedDriveAckId);
#endif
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
    sendReply(UART_OP_OK, lightingAckId);
#endif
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
void ApplicationFunctionSet::CMD_UltrasoundModuleStatus_xxx0(uint8_t is_get, uint8_t id)
{
  const uint16_t distance = AppULTRASONIC.Distance();
  if (1 == is_get) //ultrasonic sensor  is_get Start     true：has obstacle / false: no obstable
  {
    sendReply(function_xxx(distance, 0, ObstacleDetection) ? UART_OP_TRUE : UART_OP_FALSE, id);
  }
  else if (2 == is_get) //ultrasonic sensor is_get data
  {
    sendValue(id, distance);
  }
}
/*
  N22:command
  CMD mode：Tracking module receives and feeds back tracing status and data according to the control command of APP terminal
  Input：
*/
void ApplicationFunctionSet::CMD_TraceModuleStatus_xxx0(uint8_t is_get, uint8_t id)
{
  if (0 == is_get) /*Get left IR sensor status*/
    sendValue(id, TrackingData_L);
  else if (1 == is_get) /*Get middle IR sensor status*/
    sendValue(id, TrackingData_M);
  else if (2 == is_get) /*Get right IR sensor status*/
    sendValue(id, TrackingData_R);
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
// Immediate STOP of both tracks, without touching the camera or lights.
static void stopDrive()
{
  remoteLease.clear();
  setMotor(direction_just, 0, direction_just, 0, control_disable);
}

// Copies a message of the expected size out of the receive buffer.
#define READ_MESSAGE(Type, SIZE, name) \
  if (length != SIZE) return;          \
  Type name;                           \
  Decode##Type(&name, body)

/*Commands from the ESP32, one message per loop pass. See docs/uart-protocol.md*/
void ApplicationFunctionSet::ApplicationFunctionSet_SerialPortDataAnalysis(void)
{
  static UartReceiver receiver;
  UartReceiver::Event event = UartReceiver::None;
  while (event == UartReceiver::None && Serial.available() > 0)
    event = receiver.feed(Serial.read());
  if (event == UartReceiver::None) return;
  RemoteSafetyTick();
  if (event == UartReceiver::Stop) /*N100: clear all functions and enter standby mode*/
  {
    stopDrive();
    Application_ConquerorCarxxx0.Functional_Mode = CMD_ClearAllFunctions_Standby_mode;
    sendPlain(UART_OP_DONE);
  }
  else if (event == UartReceiver::Message)
  {
    HandleMessage(receiver.op(), receiver.body(), receiver.length());
  }
  else if (receiver.peerSpeaksText())
  {
    // An ESP32 with the former JSON firmware. Nothing but STOP is executed.
    // Its cockpit shows "Command rejected" when it receives this text.
    Serial.print(F("{pilot_busy}"));
    Serial.write(uint8_t(0)); // keep the next binary message separate
  }
  else
  {
    sendPlain(UART_OP_HELLO); // tells the ESP32 which version runs here
  }
}

void ApplicationFunctionSet::HandleMessage(uint8_t op, uint8_t *body, uint8_t length)
{
  /*Please view the following code blocks in conjunction with the Communication protocol for Smart Robot Car.pdf*/
  switch (op)
  {
  case UART_OP_HELLO:
    sendPlain(UART_OP_HELLO);
    break;

  case UART_OP_KEEPALIVE: // N121. Never restarts a stopped/expired drive.
    remoteLease.refresh(millis());
    break;

  case UART_OP_CLEAR: // N110: clear all functions and enter programming mode
  {
    READ_MESSAGE(UartTagged, BYTES_LENGTH_UART_TAGGED, m);
    Application_ConquerorCarxxx0.Functional_Mode = CMD_ClearAllFunctions_Programming_mode;
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_MOTOR: // N1: motor control mode
  {
    READ_MESSAGE(UartMotor, BYTES_LENGTH_UART_MOTOR, m);
    remoteLease.arm(millis());
    Application_ConquerorCarxxx0.Functional_Mode = CMD_MotorControl;
    CMD_is_MotorSelection = m.selection;
    CMD_is_MotorSpeed = m.speed;
    CMD_is_MotorDirection = m.direction;
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_CAR_TIMED: // N2: direction and speed with a time limit
  {
    READ_MESSAGE(UartCarTimed, BYTES_LENGTH_UART_CAR_TIMED, m);
    remoteLease.arm(millis());
    Application_ConquerorCarxxx0.Functional_Mode = CMD_CarControl_TimeLimit;
    CMD_is_CarDirection = m.direction;
    CMD_is_CarSpeed = m.speed;
    CMD_is_CarTimer = m.duration;
    timedDriveAckId = m.id; // acknowledged when the time is over
    Application_ConquerorCarxxx0.CMD_CarControl_Millis = millis();
  }
  break;

  case UART_OP_CAR: // N3: direction and speed without a time limit
  {
    READ_MESSAGE(UartCar, BYTES_LENGTH_UART_CAR, m);
    remoteLease.arm(millis());
    Application_ConquerorCarxxx0.Functional_Mode = CMD_CarControl_NoTimeLimit;
    CMD_is_CarDirection = m.direction;
    CMD_is_CarSpeed = m.speed;
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_WHEELS: // N4: motor speeds
  {
    READ_MESSAGE(UartWheels, BYTES_LENGTH_UART_WHEELS, m);
    remoteLease.arm(millis());
    Application_ConquerorCarxxx0.Functional_Mode = CMD_MotorControl_Speed;
    CMD_is_MotorSpeed_L = m.left;
    CMD_is_MotorSpeed_R = m.right;
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_SERVO: // N5. Leaves the motors in their current mode.
  {
    READ_MESSAGE(UartServo, BYTES_LENGTH_UART_SERVO, m);
    if (!m.axis) break;
    AppServo.DeviceDriverSet_Servo_controls(m.axis, m.angle);
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_LIGHT_TIMED: // N7. No motion mode change.
  {
    READ_MESSAGE(UartLightTimed, BYTES_LENGTH_UART_LIGHT_TIMED, m);
    lighting.request(m.sequence, m.red, m.green, m.blue, millis(), m.duration);
    lightingAckId = m.id; // acknowledged when the time is over
  }
  break;

  case UART_OP_LIGHT: // N8: until replaced or explicitly cleared
  {
    READ_MESSAGE(UartLight, BYTES_LENGTH_UART_LIGHT, m);
    lighting.request(m.sequence, m.red, m.green, m.blue, millis(), 0);
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_RANGE: // N21: ultrasonic sensor
  {
    READ_MESSAGE(UartQuery, BYTES_LENGTH_UART_QUERY, m);
    CMD_UltrasoundModuleStatus_xxx0(m.what, m.id);
  }
  break;

  case UART_OP_LINE: // N22: line sensors
  {
    READ_MESSAGE(UartQuery, BYTES_LENGTH_UART_QUERY, m);
    CMD_TraceModuleStatus_xxx0(m.what, m.id);
  }
  break;

  case UART_OP_GROUND: // N23: is the car standing on the ground
  {
    READ_MESSAGE(UartTagged, BYTES_LENGTH_UART_TAGGED, m);
    sendReply(Car_LeaveTheGround ? UART_OP_FALSE : UART_OP_TRUE, m.id);
  }
  break;

  case UART_OP_TANK: /*N120: independent tank drive (custom). Sets BOTH motors in one atomic call so per-track control never fights the shared TB6612 STBY. A = right track, B = left track (both direction 1 = robot forward).*/
  {
    READ_MESSAGE(UartTank, BYTES_LENGTH_UART_TANK, m);
    if (m.a_direction > 2 || m.b_direction > 2)
    {
      stopDrive();
      Application_ConquerorCarxxx0.Functional_Mode = CMD_ClearAllFunctions_Standby_mode;
      break;
    }
    if (m.a_direction == 0) m.a_speed = 0; /*direction 0 = stop that track (PWM 0)*/
    if (m.b_direction == 0) m.b_speed = 0;
    if (m.a_speed == 0 && m.b_speed == 0)
    {
      Application_ConquerorCarxxx0.Motion_Control = stop_it;
      Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
      stopDrive();
      break;
    }
    remoteLease.arm(millis());
    Application_ConquerorCarxxx0.Functional_Mode = CMD_TankDrive;
    // Gyro assistance is an explicit opt-in of every single command.
    setMotor(
        /*direction_A*/ (m.a_direction == 2) ? direction_back : direction_just, /*speed_A*/ m.a_speed,
        /*direction_B*/ (m.b_direction == 2) ? direction_back : direction_just, /*speed_B*/ m.b_speed,
        /*controlED*/ control_enable, m.gyro);
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_ARCADE: // N122: manual forward/turn intent; no velocity units.
  {
    READ_MESSAGE(UartArcade, BYTES_LENGTH_UART_ARCADE, m);
    if (!manual_motion::valid(m.forward, m.turn) || manual_motion::neutral(m.forward, m.turn))
    {
      // Neutral follows the same immediate STOP path as N120.
      Application_ConquerorCarxxx0.Motion_Control = stop_it;
      Application_ConquerorCarxxx0.Functional_Mode = Standby_mode;
      stopDrive();
      break;
    }
    const auto tracks = manual_motion::mix(m.forward, m.turn);
    remoteLease.arm(millis(), RemoteLease::manual_ttl_ms);
    Application_ConquerorCarxxx0.Functional_Mode = CMD_ArcadeDrive;
    setMotor(tracks.a >= 0, uint8_t(manual_motion::magnitude(tracks.a)),
             tracks.b >= 0, uint8_t(manual_motion::magnitude(tracks.b)),
             control_enable, m.gyro && manual_motion::straight(m.forward, m.turn));
    sendReply(UART_OP_OK, m.id);
  }
  break;

  case UART_OP_CAMERA: // N123: camera direction, independent of drive/motor lease.
  {
    READ_MESSAGE(UartCamera, BYTES_LENGTH_UART_CAMERA, m);
    if (m.pan >= -1 && m.tilt >= -1)
      AppServo.DeviceDriverSet_Servo_manual(m.pan, m.tilt);
    // No per-renewal reply: N5 retains its tagged response.
  }
  break;

  case UART_OP_MODE: // N101: switch the car mode
  {
    READ_MESSAGE(UartSelect, BYTES_LENGTH_UART_SELECT, m);
    if (m.value < 1 || m.value > 3) break;
    remoteLease.arm(millis());
    Application_ConquerorCarxxx0.Functional_Mode =
        m.value == 1 ? TraceBased_mode : m.value == 2 ? ObstacleAvoidance_mode : Follow_mode;
    sendPlain(UART_OP_DONE);
  }
  break;

  case UART_OP_BRIGHTNESS: // N105: FastLED brightness adjustment
  {
    READ_MESSAGE(UartSelect, BYTES_LENGTH_UART_SELECT, m);
    if (1 == m.value && (CMD_is_FastLED_setBrightness < 250))
    {
      CMD_is_FastLED_setBrightness += 5;
    }
    else if (2 == m.value && (CMD_is_FastLED_setBrightness > 0))
    {
      CMD_is_FastLED_setBrightness -= 5;
    }
    FastLED.setBrightness(CMD_is_FastLED_setBrightness);
  }
  break;

  case UART_OP_NUDGE: // N106: camera servo step
  {
    READ_MESSAGE(UartSelect, BYTES_LENGTH_UART_SELECT, m);
    if (m.value >= 1 && m.value <= 5) ApplicationFunctionSet_Servo(m.value);
  }
  break;

  case UART_OP_ROCKER: // N102: rocker control mode
  {
    READ_MESSAGE(UartSelect, BYTES_LENGTH_UART_SELECT, m);
    Application_ConquerorCarxxx0.Functional_Mode = Rocker_mode;
    Rocker_temp = m.value;
    if (Rocker_temp >= 1 && Rocker_temp <= 8)
    {
      remoteLease.arm(millis());
      Application_ConquerorCarxxx0.Motion_Control =
          ConquerorCarMotionControl(Rocker_temp - 1); // 1..8 in enum order
    }
    else
    {
      stopDrive();
      Application_ConquerorCarxxx0.Motion_Control = stop_it;
    }
  }
  break;

  default:
    break;
  }
}
