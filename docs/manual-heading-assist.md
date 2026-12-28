# Optional manual heading assist (issue #53)

This is the WPILib **TeleOp heading stabilization principle**, not a
dependency on WPILib or a navigation feature. The operator still commands
both tracks, speed and direction. The UNO can make a bounded
proportional-integral steering correction while an explicitly straight manual command is active.
It never starts motion, selects a waypoint, turns to a preset angle,
extends a lease, or bypasses the existing PWM ramp/STOP path.

## Why an explicit request?

The previous cockpit (#53/#55) sent N120 for all manual inputs. Two
independent sticks could happen to command equal nonzero PWM in the same
direction, so the UNO could not infer straight intent from equal tracks.
The new [N122 manual intent](manual-motion-intent.md) carries forward
and turn demand directly; N120 remains backward-compatible for raw clients.

The optional checkbox **Use gyro for straight forward/reverse** in Controls
& settings is off on every page load. Changing it stops the currently held
drive; the operator makes a fresh input. If enabled, only explicitly
straight forward/reverse input adds integer `"G":1` to N122. For Arcade
Drive the stick must be within 10 degrees of straight forward or reverse
(`GP_STRAIGHT`), because a thumb never holds it exactly upright. In that zone
the turn demand is exactly zero, with or without assistance; from its edge to
the diagonal the angle is stretched, so steering starts from zero without a
jump. This is decided **before transport quantization**. Even a small
deliberate turn beyond the zone that rounds to zero turn demand removes the flag on the next normally
paced target. The UNO also requires N122 turn demand to be zero. Legacy
N120 accepts G=1 only for equal nonzero signed targets, as before. The
experimental UI no longer exposes independent gamepad control. It is not
a persistent robot mode. The UI shows a request, not feedback that the
sensor is calibrated or that assistance is currently applied.

Example ordinary request:

```json
{"H":"t","N":122,"D1":500,"D2":0,"G":1}
```

No G means ordinary unassisted manual driving; anything other than
integer G=1 is off. For N122 even G=1 is ignored for nonzero turn or
neutral. The ESP32 adapter forwards the optional field unchanged in the
same bounded latest-target queue; STOP/neutral normalization does not
depend on G. The tagged acknowledgement does not assert that the gyro is
usable. Older N120 firmware ignores the additional N120 field; the new
cockpit and N122 require both updated controllers. Bitproto can later
carry the explicit intent rather than inferring it.

One optional field adds 6 bytes (~6.25 ms of ordinary serialized wire time
at 9600 baud, 8N1) when it is present. Baud, protocol framing, other commands,
camera, LED, Wi-Fi and diagnostics are unchanged.

## State, sampling and limits

- Reuse the checked register access from #34. The zero offset is the mean of
  100 samples and is accepted only if they spread by less than about
  1.5 degrees/s and the mean is within the sensor's +/-20 degrees/s range.
  Switched on in someone's hand, the robot therefore waits until it stands
  still. While it stays in standby, the offset is measured again every 2 s to
  follow temperature drift; a window with movement is dropped. A perfectly
  constant slow rotation cannot be told from an offset. Only after calibration is ready, one bias-corrected raw Z-rate
  read is scheduled per 20 ms while the explicit request is eligible.
  The existing AVR Wire 2.5 ms *internal wait* timeout remains; the
  control tick never makes I2C calls or stops the motors for sampling.
- Capture the relative heading reference from fresh samples only when
  the applied tracks agree in the intended direction (or are both
  zero). In particular, a previous deliberate turn/reversal is not
  captured once and pursued during a later unrelated command. After such a
  turn the course is taken 200 ms after the tracks agree again, because the
  chassis still swings for a moment. A same-direction
  speed change retains the reference. Reversal and disabling clear it.
- Estimate change of yaw by integrating bias-corrected raw rate using
  elapsed sample time. The existing legacy yaw function's per-sample
  0.05-degree cutoff would discard slow rotation (at 10 ms it corresponds
  to 5 degrees/s). This independent relative estimate accumulates before
  rounding to degrees instead; it does not reuse an old integrated yaw or
  change legacy mode logic. It uses no heap allocation.
- 6 PWM units per degree plus 6 per degree and second suggest steering. The
  integral part remembers the trim that unequal motors need; with a
  proportional part alone (formerly 1 unit per degree) the robot had to
  stay several degrees off course to get that trim. The integral starts from
  zero with every new course. Assistance slows only one side, by at most 30% of
  the requested PWM or 64 units, whichever is less; it never raises
  either target above the requested cap or reverses a track. The
  existing 20 ms ramp and its increase/decrease/reversal limits apply
  to these suggestions exactly as to direct commands. No minimum PWM, automatic acceleration pulse or tracking of
  an external object is involved.
- If the gyro is not calibrated/readable, a sample gap/age exceeds
  60 ms, or the relative yaw error leaves the small assistance domain
  (30 degrees), the assistant state falls back to the original unassisted
  request. It cannot re-engage from samples alone; a new explicit flagged
  packet is needed. This is a conservative software guard, not a sensor
  accuracy specification.
- The motor path checks the existing lease and ramp state. STOP, neutral,
  expiry, a new unflagged request, or leaving manual tank mode cancels
  the reference; the original direct STOP path still disables the driver
  without waiting for sampling.

The stock Z sign and right/left mapping are preserved from the old
ELEGOO straight-motion convention. Neither the sign on this particular
physical shield nor the nominal gain has been measured. Consequently the
feature is opt-in. The gyro measures **angular rate**, not RPM, linear
speed, traction, static friction, or a track's ability to overcome its
breakaway threshold. Slowing the faster side can help a modest yaw
asymmetry but cannot make a stuck side start turning; #44 still requires
physical observation. Six-axis gyro yaw drifts without an absolute
heading reference. No claim is made about position or physical
straightness, especially across a long drive or uneven terrain.

## Research (primary project sources)

- [WPILib TeleOp heading stabilization](https://docs.wpilib.org/en/latest/docs/software/hardware-apis/sensors/gyros-software.html#stabilizing-heading-while-driving):
  the most applicable architecture; combine the driver's longitudinal input
  with a proportional gyro-heading correction. We use the idea, not its
  framework, PID gains, motor mixer or examples that turn to a heading.
- [Official ELEGOO Conqueror archive](https://github.com/elegooofficial/ELEGOO-Conqueror-Robot-Tank-Kit/blob/main/ConquerorCar_Driver_20210104.zip):
  the legacy sketch corrects forward/backward yaw with proportional PWM
  differences, but stops the motors during gyro reads and forces a
  nonzero minimum PWM. Neither behavior is reinstated. The separate
  [newer official ELEGOO V4.0 wheeled kit](https://github.com/elegooofficial/ELEGOO-Smart-Robot-Car-Kit-V4.0-New/blob/main/MotionControl.cpp)
  implements periodic PID and a minimum PWM; it is not the same
  drivetrain and its tuning/limits are not appropriate here.
- [Maarten Pennings' MPU6050/TT educational example](https://github.com/maarten-pennings/MPU6050/blob/master/examples/Pid/pid.ino)
  demonstrates relative course capture and capped correction on a small
  controller, but its fixed forward speed and blocking sensor retry
  make it unsuitable to copy into the foreground.
- [Pololu AVR inertial sensor example](https://github.com/pololu/zumo-32u4-arduino-library/blob/master/examples/InertialSensors/InertialSensors.ino)
  documents the raw-rate scale/calibration distinction, while
  [Prof. Craven's Zumo HeadingHold example](https://github.com/pvcraven/zumo_32u4_examples/blob/master/HeadingHold/HeadingHold.ino)
  has encoders and blocking distance routines which our manually driven
  platform neither has nor needs.
- [FTC IMU heading reference and drift](https://ftc-docs.firstinspires.org/en/latest/programming_resources/imu/imu.html#reset-heading)
  explains why a relative reference and correct sensor orientation matter;
  gravity cannot resolve yaw drift.
- [InvenSense MPU6050 data sheet, §6.1](https://invensense.tdk.com/wp-content/uploads/2015/02/MPU-6000-Datasheet.pdf#page=12)
  specifies 131 LSB per degree/s at the configured +/-250 degree/s range
  and substantial device-specific zero-rate offset. Stationary
  calibration is retained rather than assuming an offset.

## Chassis model

`tests/straight_drive.cpp` puts the actual gyro driver, assistance and ramp
into a simple simulated chassis. 2,400 runs over 3 m at 40-100% PWM, both ways,
draw random motor strength (+/-8% per track), dead zones (45-70 PWM, up to 8
apart), response lag, yaw disturbances, gyro noise and offset drift:

| | Runs within 15 cm of the line |
| --- | ---: |
| No assistance | 167 |
| Former assistance (P 1/degree, 24 PWM), same gyro offset | 669 |
| This assistance | 2,400 (worst 5 cm) |

`tools/test_uno_heading_simavr.sh` runs the compiled production firmware
against one such chassis through its real motor pins and I2C bus.

All chassis numbers are **assumptions**. The model shows that the logic is
sound and tolerant, not how straight this robot will drive. A sensor mounted
the other way round would steer the wrong way until the 30 degree limit ends
assistance; the model checks that this stays within the requested PWM. The
sign and gains need one check on the robot, so the option stays off by default.

## Verification without physical hardware

The pure heading state and actual ramp are exercised together in host tests.
The existing MPU fixture checks the newly scheduled raw sample uses the
actual checked register access and stationary bias without touching the
legacy accumulator. The real deck JavaScript verifies the default-off,
explicit forward/reverse flag, independent tracks, toggle STOP and
neutral rearming. The dispatcher regression verifies the flag remains in
an ordinary latest target and is cancelled exactly as before. The
existing UNO simulator regression also checks ordinary flagged,
unflagged and explicit-off packets fit the actual AVR parser and STOP
remains immediate; the MPU register stub does not establish physical gyro
behavior. The translation of the `G` field from JSON to the UART message is
covered by `tests/uno_link.cpp` and the tagged-command simulator checks.

Build/run using the pinned entry points:

```sh
make test
make build TARGET=uno
make build TARGET=s3 DUMMY=1
make build TARGET=wrover DUMMY=1
tools/test_uno_simavr.sh
tools/test_uno_camera_simavr.sh
tools/test_uno_led_simavr.sh
tools/test_uno_peripheral_simavr.sh
tools/test_uno_heading_simavr.sh
```

Figures of the original change (#54). Baseline cccf16141a73 (identical UNO source in e216157), same pinned AVR toolchain:

| | Baseline | This change | Delta |
| --- | ---: | ---: | ---: |
| Flash (32,256 bytes max) | 26,566 | 27,672 | +1,106 |
| Static SRAM (2,048 bytes max) | 1,020 | 1,039 | +19 |
| SRAM remaining for stack + heap | 1,028 | 1,009 | -19 |

The rebased local host suite passed 56 pytest tests plus JS/C++ regressions,
all four ordinary AVR simulator scripts, and the existing Chromium
direct/proxy, desktop/phone smoke test using only its loopback fixture.
Both pinned ESP32 compile-only builds passed (S3: 1,112,606 B Flash /
59,464 B static SRAM; WROVER: 1,148,310 B / 59,704 B).

These are compiled resource counts, not dynamic stack/heap measurements.
Sampling has no added I2C work while assistance is off. At the AVR default
100 kHz Wire bus, a two-byte register read uses roughly 45 clock bits
(~0.45 ms plus start/stop and software overhead), nominally 50 reads/s
only while eligible; this is a wire-time estimate, not measured CPU load.
Ordinary automatic Windows CI and optional Linux/macOS test workflows
are unchanged. No physical device operation or firmware upload was
performed. Physical sign, course accuracy, actual motor behavior, and
latency when assistance is enabled remain unverified and #44 is not
closed by this software-only change.
