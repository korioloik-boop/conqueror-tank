#include "../ConquerorCar_Driver_20220311/ManualMotionIntent.h"
#include "../ConquerorCar_Driver_20220311/ManualDriveRamp.h"
#include "../esp32-cam-sta/manual_motion_wire.h"
#include "../esp32-cam-sta/command_dispatch.h"
#include <cassert>
#include <cmath>
#include <algorithm>
#include <cstdio>

using manual_motion::Tracks;
static int16_t quantize(double x) {
  return int16_t(std::lround(x * manual_motion::Scale));
}
static Tracks priorArcade(double x,double y) {
  const double r=std::hypot(x,y);
  if(r<=.35)return {0,0};
  const double strength=(std::min(1.0,r)-.35)/.65;
  const double scale=255*strength/(std::fabs(x)+std::fabs(y));
  return {int16_t(std::lround((-y-x)*scale)),int16_t(std::lround((-y+x)*scale))};
}
static Tracks bodyArcade(double x,double y) {
  const double r=std::hypot(x,y);
  if(r<=.35)return {0,0};
  const double s=(std::min(1.0,r)-.35)/.65;
  if(std::lround(s*255)==0)return {0,0};
  return manual_motion::mix(quantize(-y/r*s),quantize(x/r*s));
}
static void same(Tracks a, int16_t expectedA,int16_t expectedB) {
  assert(a.a==expectedA && a.b==expectedB);
}
static void compare(Tracks a, Tracks b, int tolerance=1) {
  assert(std::abs(a.a-b.a)<=tolerance);
  assert(std::abs(a.b-b.b)<=tolerance);
  assert(std::abs(a.a)<=255 && std::abs(a.b)<=255);
}
static int peak(Tracks a) { return std::max(std::abs(a.a),std::abs(a.b)); }

static void cardinal_and_radial() {
  using manual_motion::mix;
  same(mix(0,0),0,0);
  same(mix(1000,0),255,255);
  same(mix(-1000,0),-255,-255);
  same(mix(0,1000),-255,255);
  same(mix(0,-1000),255,-255);
  same(mix(707,707),0,255);
  same(mix(707,-707),255,0);
  same(mix(-707,707),-255,0);
  same(mix(-707,-707),0,-255);
  same(mix(500,0),128,128);
  same(bodyArcade(.35,0),0,0);
  same(bodyArcade(.24,.24),0,0);
  same(bodyArcade(.351,0),0,0);
  // Grid of ordinary stick positions: integer body transport maintains the
  // former #56 continuous radial law to within one PWM code.
  for(int xi=-50;xi<=50;++xi)for(int yi=-50;yi<=50;++yi) {
    double x=xi/50.0,y=yi/50.0;
    compare(bodyArcade(x,y),priorArcade(x,y));
  }
  const double radius=.8;
  const int cap=peak(bodyArcade(0,-radius));
  Tracks before=bodyArcade(0,-radius);
  for(double angle=.002;angle<=.7854;angle+=.002) {
    const double x=radius*std::sin(angle),y=-radius*std::cos(angle);
    const auto now=bodyArcade(x,y);
    compare(now,priorArcade(x,y));
    assert(std::abs(now.b-cap)<=1 && now.a<=before.a+1 && before.a-now.a<=3);
    const auto mirrored=bodyArcade(-x,y), reversed=bodyArcade(-x,-y);
    same(mirrored,now.b,now.a);same(reversed,-now.a,-now.b);
    before=now;
  }
}
static void keyboard_and_touch() {
  const double d=1/std::sqrt(10.0);
  const double forward[8]={1,-1,0,0,3*d,-3*d,3*d,-3*d};
  const double turn[8]={0,0,-1,1,-d,d,d,-d};
  for(int pwm=0;pwm<=255;++pwm) {
    const int half=pwm/2;
    const Tracks expected[8]={{int16_t(pwm),int16_t(pwm)},{int16_t(-pwm),int16_t(-pwm)},
      {int16_t(pwm),int16_t(-pwm)},{int16_t(-pwm),int16_t(pwm)},
      {int16_t(pwm),int16_t(half)},{int16_t(-pwm),int16_t(-half)},
      {int16_t(half),int16_t(pwm)},{int16_t(-half),int16_t(-pwm)}};
    for(int dir=0;dir<8;++dir) {
      const auto actual=manual_motion::mix(quantize(forward[dir]*pwm/255.0),
                                           quantize(turn[dir]*pwm/255.0));
      compare(actual,expected[dir]);
      assert(peak(actual)==pwm); // selected cap retained exactly
    }
  }
}
static void wire_contract() {
  using manual_motion_wire::Kind;
  assert(manual_motion::Scale==manual_motion_wire::Scale);
  assert(manual_motion_wire::Opcode==122);
  const int values[]={-1000,-501,-2,-1,0,1,2,501,1000};
  for(int f:values)for(int t:values) {
    const auto kind=manual_motion_wire::classify(true,f,t);
    const auto tracks=manual_motion::mix(int16_t(f),int16_t(t));
    assert((kind==Kind::Neutral)==(tracks.a==0 && tracks.b==0));
    assert((kind==Kind::Neutral)==manual_motion::neutral(f,t));
    if(t)assert(!manual_motion::straight(f,t));
  }
  assert(manual_motion::straight(500,0) && manual_motion::straight(-500,0));
  const auto subtle=manual_motion::mix(1000,1);
  // A tiny intentional turn is ineligible regardless of equal integer outputs.
  assert(!manual_motion::straight(1000,1));assert(peak(subtle)<=255);
}
static void with_existing_ramp() {
  ManualDriveRamp ramp;
  auto forward=manual_motion::mix(500,0);
  ramp.target(forward.a,forward.b,0);
  for(uint32_t t=20;t<=400;t+=20)ramp.tick(t);
  assert(ramp.applied_a==128 && ramp.applied_b==128);
  auto turn=manual_motion::mix(500,150);
  ramp.target(turn.a,turn.b,400);
  const int16_t oldA=ramp.applied_a,oldB=ramp.applied_b;
  ramp.tick(420);
  assert(std::abs(ramp.applied_a-oldA)<=ManualDriveRamp::fall);
  assert(std::abs(ramp.applied_b-oldB)<=ManualDriveRamp::fall);
  auto stop=manual_motion::mix(0,0);
  ramp.target(stop.a,stop.b,420);
  assert(!ramp.active());
}
int main() {
  cardinal_and_radial();
  keyboard_and_touch();
  wire_contract();
  with_existing_ramp();
  std::puts("Manual signed intent: former Arcade geometry, radial/cap, wire-neutral parity and ramp passed");
}
