/*
 * @Author: ELEGOO
 * @Date: 2019-10-22 11:59:09
 * @LastEditTime: 2020-12-18 11:42:40
 * @LastEditors: Changhua
 * @Description: conqueror robot tank
 * @FilePath: 
 */
#include "DeviceDriverSet_xxx0.h"
#include "ApplicationFunctionSet_xxx0.h"
#include "PeripheralSchedule.h"
#include <util/atomic.h>
#include <avr/wdt.h>

static void
delay_xxx(uint16_t _ms)
{
  wdt_reset();
  for (unsigned long i = 0; i < _ms; i++)
  {
    delay(1);
    Application_FunctionSet.RemoteSafetyTick();
  }
}
/*RBG LED*/
void DeviceDriverSet_RBGLED::DeviceDriverSet_RBGLED_Render(CRGB colour)
{
  // FastLED masks interrupts while it transmits, which would delay a servo
  // edge and lengthen that pulse. Every caller requests its colour again on
  // the next loop, so a change simply waits for the gap between pulses.
  if (!DeviceDriverSet_Servo::DeviceDriverSet_Servo_betweenPulses()) return;
  // The LED takes a new colour only after 280 us without data. Do not record a
  // colour as shown when it would come too early; the next loop repeats it.
  static uint32_t sentAt;
  if (uint32_t(micros() - sentAt) < 300) return;
  // Only the actual display path transmits WS2812 bits; idle duplicate frames
  // are unnecessary.
  if (!lastRefresh.changed(colour.r, colour.g, colour.b, FastLED.getBrightness()))
    return;
  leds[0] = colour;
  FastLED.show();
  sentAt = micros();
}
void DeviceDriverSet_RBGLED::DeviceDriverSet_RBGLED_xxx(uint16_t Duration, uint8_t Traversal_Number, CRGB colour)
{
  if (NUM_LEDS < Traversal_Number)
  {
    Traversal_Number = NUM_LEDS;
  }
  for (int Number = 0; Number < Traversal_Number; Number++)
  {
    DeviceDriverSet_RBGLED_Render(colour);
    delay_xxx(Duration);
  }
}
void DeviceDriverSet_RBGLED::DeviceDriverSet_RBGLED_Init(uint8_t set_Brightness)
{
  FastLED.addLeds<NEOPIXEL, PIN_RBGLED>(leds, NUM_LEDS);
  // By default a second transfer within 2.5 ms waits inside FastLED, so it could
  // still start in a servo pulse that began after the check in _Render().
  FastLED.setMaxRefreshRate(0);
  FastLED.setBrightness(set_Brightness);
  lastRefresh.reset();
}
#if _Test_DeviceDriverSet
void DeviceDriverSet_RBGLED::DeviceDriverSet_RBGLED_Test(void)
{
  DeviceDriverSet_RBGLED_Render(CRGB::White);
  delay_xxx(50);
  DeviceDriverSet_RBGLED_Render(CRGB::Red);
  delay_xxx(50);
  DeviceDriverSet_RBGLED_xxx(50 /*Duration*/, 5 /*Traversal_Number*/, CRGB::Black);
}
#endif

void DeviceDriverSet_RBGLED::DeviceDriverSet_RBGLED_Color(uint8_t LED_s, uint8_t r, uint8_t g, uint8_t b)
{
  // Index 0 and the all-LED selector (NUM_LEDS) address the one shield LED.
  // Other selectors were blank after the application's old clearing pass.
  // Render the intended final color once; showColor()+show() previously sent
  // two frames, with the second restoring the old pixel buffer.
  DeviceDriverSet_RBGLED_Render(LED_s <= NUM_LEDS ? CRGB(r, g, b) : CRGB::Black);
}

/*Key*/
uint8_t DeviceDriverSet_Key::keyValue = 0;

static void attachPinChangeInterrupt_GetKeyValue(void)
{
  DeviceDriverSet_Key Key;
  static uint32_t keyValue_time = 0;
  static uint8_t keyValue_temp = 0;
  if ((millis() - keyValue_time) > 500)
  {
    keyValue_temp++;
    keyValue_time = millis();
    if (keyValue_temp > keyValue_Max)
    {
      keyValue_temp = 0;
    }
    Key.keyValue = keyValue_temp;
  }
}
void DeviceDriverSet_Key::DeviceDriverSet_Key_Init(void)
{
  pinMode(PIN_Key, INPUT_PULLUP);
  //attachPinChangeInterrupt(PIN_Key, attachPinChangeInterrupt_GetKeyValue, FALLING);
  attachInterrupt(0, attachPinChangeInterrupt_GetKeyValue, FALLING);
}

#if _Test_DeviceDriverSet
void DeviceDriverSet_Key::DeviceDriverSet_Key_Test(void)
{
  Serial.println(DeviceDriverSet_Key::keyValue);
}
#endif

void DeviceDriverSet_Key::DeviceDriverSet_key_Get(uint8_t *get_keyValue)
{
  *get_keyValue = keyValue;
}

/*ITR20001 Detection*/
bool DeviceDriverSet_ITR20001::DeviceDriverSet_ITR20001_Init(void)
{
  pinMode(PIN_ITR20001xxxL, INPUT);
  pinMode(PIN_ITR20001xxxM, INPUT);
  pinMode(PIN_ITR20001xxxR, INPUT);
  return false;
}
int DeviceDriverSet_ITR20001::DeviceDriverSet_ITR20001_getAnaloguexxx_L(void)
{
  return analogRead(PIN_ITR20001xxxL);
}
int DeviceDriverSet_ITR20001::DeviceDriverSet_ITR20001_getAnaloguexxx_M(void)
{
  return analogRead(PIN_ITR20001xxxM);
}
int DeviceDriverSet_ITR20001::DeviceDriverSet_ITR20001_getAnaloguexxx_R(void)
{
  return analogRead(PIN_ITR20001xxxR);
}
#if _Test_DeviceDriverSet
void DeviceDriverSet_ITR20001::DeviceDriverSet_ITR20001_Test(void)
{
  Serial.print("\tL=");
  Serial.print(analogRead(PIN_ITR20001xxxL));

  Serial.print("\tM=");
  Serial.print(analogRead(PIN_ITR20001xxxM));

  Serial.print("\tR=");
  Serial.println(analogRead(PIN_ITR20001xxxR));
}
#endif

/*Voltage Detection*/
void DeviceDriverSet_Voltage::DeviceDriverSet_Voltage_Init(void)
{
  pinMode(PIN_Voltage, INPUT);
  //analogReference(INTERNAL);
}
float DeviceDriverSet_Voltage::DeviceDriverSet_Voltage_getAnalogue(void)
{
  //float Voltage = ((analogRead(PIN_Voltage) * 5.00 / 1024) * 7.67); //7.66666=((10 + 1.50) / 1.50)
  float Voltage = (analogRead(PIN_Voltage) * 0.0375);
  Voltage = Voltage + (Voltage * 0.08); //Compensation 8%
  //return (analogRead(PIN_Voltage) * 5.00 / 1024) * ((10 + 1.50) / 1.50); //Read voltage value
  return Voltage;
}

#if _Test_DeviceDriverSet
void DeviceDriverSet_Voltage::DeviceDriverSet_Voltage_Test(void)
{
  //float Voltage = ((analogRead(PIN_Voltage) * 5.00 / 1024) * 7.67); //7.66666=((10 + 1.50) / 1.50)
  float Voltage = (analogRead(PIN_Voltage) * 0.0375); //7.66666=((10 + 1.50) / 1.50)
  Voltage = Voltage + (Voltage * 0.08);               //Compensation 8%
  //Serial.println(analogRead(PIN_Voltage) * 4.97 / 1024);
  Serial.println(Voltage);
}
#endif
/*Motor control*/
void DeviceDriverSet_Motor::DeviceDriverSet_Motor_Init(void)
{
  pinMode(PIN_Motor_PWMA, OUTPUT);
  pinMode(PIN_Motor_PWMB, OUTPUT);
  pinMode(PIN_Motor_AIN_1, OUTPUT);
  pinMode(PIN_Motor_BIN_1, OUTPUT);
  pinMode(PIN_Motor_STBY, OUTPUT);
  digitalWrite(PIN_Motor_STBY, LOW);
}

#if _Test_DeviceDriverSet
void DeviceDriverSet_Motor::DeviceDriverSet_Motor_Test(void)
{
  //A...Right
  //B...Left
  digitalWrite(PIN_Motor_STBY, HIGH);

  digitalWrite(PIN_Motor_AIN_1, HIGH);
  analogWrite(PIN_Motor_PWMA, 100);
  digitalWrite(PIN_Motor_BIN_1, HIGH);
  analogWrite(PIN_Motor_PWMB, 100);
  delay_xxx(1000);

  digitalWrite(PIN_Motor_STBY, LOW);
  delay_xxx(1000);
  digitalWrite(PIN_Motor_STBY, HIGH);
  digitalWrite(PIN_Motor_AIN_1, LOW);
  analogWrite(PIN_Motor_PWMA, 100);
  digitalWrite(PIN_Motor_BIN_1, LOW);
  analogWrite(PIN_Motor_PWMB, 100);

  delay_xxx(1000);
}
#endif

/*
 Motor_control：AB / movement direction and speed
*/
void DeviceDriverSet_Motor::DeviceDriverSet_Motor_control(boolean direction_A, uint8_t speed_A, //Group A motor parameters
                                                          boolean direction_B, uint8_t speed_B, //Group B motor parameters
                                                          boolean controlED                     //AB enable setting (true)
                                                          )                                     //Motor control
{
  if (!controlED || (!speed_A && !speed_B)) {
    digitalWrite(PIN_Motor_STBY, LOW);
    analogWrite(PIN_Motor_PWMA, 0);
    analogWrite(PIN_Motor_PWMB, 0);
    return;
  }
  // With zero PWM, retain direction until its next nonzero step. This avoids
  // toggling a direction pin while that track's previous PWM is still applied.
  if (speed_A) digitalWrite(PIN_Motor_AIN_1, direction_A);
  analogWrite(PIN_Motor_PWMA, speed_A);
  if (speed_B) digitalWrite(PIN_Motor_BIN_1, direction_B);
  analogWrite(PIN_Motor_PWMB, speed_B);
  digitalWrite(PIN_Motor_STBY, HIGH);
}

/*ULTRASONIC*/
// D12 is PB4 / PCINT4 on the supported ATmega328P UNO. Timer1 remains
// exclusively owned by Servo; only echo edges interrupt foreground work.
static volatile peripheral::EchoCapture echoCapture;
static peripheral::Periodic pingSchedule;
static peripheral::RangeCache echoResult;

ISR(PCINT0_vect)
{
  echoCapture.edge((PINB & _BV(PB4)) != 0, micros());
}

void DeviceDriverSet_ULTRASONIC::DeviceDriverSet_ULTRASONIC_Init(void)
{
  pinMode(ECHO_PIN, INPUT);
  pinMode(TRIG_PIN, OUTPUT);
  digitalWrite(TRIG_PIN, LOW);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    PCMSK0 |= _BV(PCINT4);
    PCIFR = _BV(PCIF0);
    PCICR |= _BV(PCIE0);
  }
}

bool DeviceDriverSet_ULTRASONIC::Start(uint16_t intervalMs)
{
  if (echoCapture.busy() || !pingSchedule.due(millis(), intervalMs)) return false;
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    echoCapture.begin(micros());
    digitalWrite(TRIG_PIN, LOW);
  }
  return true;
}

void DeviceDriverSet_ULTRASONIC::Tick()
{
  uint16_t cm;
  bool complete;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    complete = echoCapture.take(micros(), cm);
  }
  if (complete) echoResult.publish(millis(), cm);
}

bool DeviceDriverSet_ULTRASONIC::Pending() const { return echoCapture.busy(); }
uint16_t DeviceDriverSet_ULTRASONIC::Distance() const { return echoResult.legacyDistance(); }
bool DeviceDriverSet_ULTRASONIC::DistanceValid() const { return echoResult.valid(millis()); }

#if _Test_DeviceDriverSet
void DeviceDriverSet_ULTRASONIC::DeviceDriverSet_ULTRASONIC_Test(void)
{
  Tick();
  if (Start(200)) {
    Serial.print("ULTRASONIC=");
    Serial.print(Distance());
    Serial.println("cm");
  }
}
#endif

/*Servo*/
#include "CameraMotion.h"

static Servo pan_servo, tilt_servo;
static camera_motion::PanTilt camera_mount;

void DeviceDriverSet_Servo::DeviceDriverSet_Servo_Init(unsigned int Position_angle)
{
  camera_mount.begin(Position_angle, millis());
  pan_servo.attach(PIN_Servo_z);
  tilt_servo.attach(PIN_Servo_y);
  pan_servo.writeMicroseconds(camera_mount.pan.pulse(MIN_PULSE_WIDTH, MAX_PULSE_WIDTH));
  tilt_servo.writeMicroseconds(camera_mount.tilt.pulse(MIN_PULSE_WIDTH, MAX_PULSE_WIDTH));
}

void DeviceDriverSet_Servo::DeviceDriverSet_Servo_control(int16_t Position_angle)
{
  camera_mount.set(1, Position_angle);
}

void DeviceDriverSet_Servo::DeviceDriverSet_Servo_controls(uint8_t Servo, int16_t Position_angle)
{
  camera_mount.set(Servo, Position_angle);
}

void DeviceDriverSet_Servo::DeviceDriverSet_Servo_nudge(uint8_t command)
{
  camera_mount.nudge(command);
}

void DeviceDriverSet_Servo::DeviceDriverSet_Servo_manual(int8_t pan, int8_t tilt)
{
  camera_mount.manual(pan, tilt, millis());
}

void DeviceDriverSet_Servo::DeviceDriverSet_Servo_stopDirectional()
{
  camera_mount.stopDirectional();
}

bool DeviceDriverSet_Servo::DeviceDriverSet_Servo_betweenPulses()
{
  // Servo runs Timer1 at 2 ticks/us, sends both pulses back to back from the
  // start of each refresh period, then waits for the next period. Leave 500 us
  // so that an LED transfer started now ends before the next pulse.
  constexpr uint16_t LastStart = 2 * (REFRESH_INTERVAL - 500UL);
  bool gap;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    gap = !(PORTB & (_BV(PB2) | _BV(PB3))) && TCNT1 < LastStart; // D10, D11
  }
  return gap;
}

void DeviceDriverSet_Servo::DeviceDriverSet_Servo_Update()
{
  if (!camera_mount.update(millis())) return;
  // Keep the independent channels attached to hold the last requested angles.
  pan_servo.writeMicroseconds(camera_mount.pan.pulse(MIN_PULSE_WIDTH, MAX_PULSE_WIDTH));
  tilt_servo.writeMicroseconds(camera_mount.tilt.pulse(MIN_PULSE_WIDTH, MAX_PULSE_WIDTH));
}
