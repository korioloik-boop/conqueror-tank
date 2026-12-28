# Manual body intent on UNO (N122, #57)

This is the experimental manual Arcade command path. One human operator still
selects direction and demand; the existing lease, STOP, track ramp and camera
paths stay in control. No actual velocity controller, autonomous function,
encoder assumptions, odometry, waypoint, or new hardware is introduced.

## Research and design rationale

The [WPILib DifferentialDrive source (v2026.2.1)](https://github.com/wpilibsuite/allwpilib/blob/v2026.2.1/wpilibj/src/main/java/edu/wpi/first/wpilibj/drive/DifferentialDrive.java)
separates Arcade operator inputs from the two-track mixer and motor-output
limit. Its normal Arcade API works with normalized inputs and rescales
both outputs together; the optional input squaring is not appropriate for
preserving the already approved linear/radial response. Its
[ChassisVelocities architecture](https://docs.wpilib.org/en/stable/docs/software/kinematics-and-odometry/intro-and-chassis-velocities.html)
is a different layer: physical forward/sideways/angular velocities are
translated into drivetrain-specific wheel velocities. The
[ROS 2 differential-drive controller](https://control.ros.org/jazzy/doc/ros2_controllers/diff_drive_controller/doc/userdoc.html#description-of-controller-s-interfaces)
likewise consumes body velocity commands, uses wheel feedback and a
command timeout; physical units depend on calibrated wheel geometry.
The useful design idea is keeping the body command separate from wheel
outputs and feedback, not implementing those physical velocity/odometry
interfaces without the necessary measurements.

This UNO therefore accepts **dimensionless manual demand**, not
`ChassisVelocities`, `cmd_vel`, RPM, metres/second or radians/second. No
full WPILib/ROS dependency or source copy. The actual mixing law preserves
the radial Arcade behavior previously merged in #56, rather than changing
it to WPILib's different normalization or squaring the inputs.

## Wire contract

The new numbered JSON request is N122. Example: forward demand at 50%
of maximum available duty cycle, no deliberate turn, explicit optional
gyro assistance:

```json
{"H":"t","N":122,"D1":500,"D2":0,"G":1}
```

| Field | Meaning |
| --- | --- |
| N | 122 (ordinary latest manual target) |
| D1 | Canonical signed integer forward/reverse demand -1000..1000, positive forward |
| D2 | Canonical signed integer right-turn demand -1000..1000, positive turns the nose right |
| G | Optional integer 1, only for explicit straight intent; omitted/0/other value is off |

D1/D2 are whole-valued JSON numbers: integer-valued decimal and exponent forms
(e.g. `500.0` or `5e2`) carry the same demand. Fractions, booleans and strings
are rejected; ESP checks their exact numeric bounds before UART handoff.
| H | Existing optional reply tag; normal accepted move returns the existing tagged `_ok` |

Both components are robot-relative signed permille; their vector magnitude
contains the desired maximum PWM fraction (capped to 1000). No field is a
real speed. Turn-positive is clockwise as viewed from above (existing
browser X-right convention), **not** the CCW-positive convention in
WPILib/ROS physical velocity examples. A is the right track, B the left.
Even a tiny nonzero turn suppresses assistance; the browser additionally
omits G before integer rounding for any intentional steering. On UNO
the flag is eligible only with D2=0 and nonzero forward demand.

Ordinary neutral includes the tiny quantized vectors whose two absolute
components are at most 1; these round to zero PWM. All adapters classify
them as drive-only priority neutral (canonical N122(0,0) on #61), rather
than reserving an ordinary queue slot or arming motion for zero output.
Global N100 remains explicit STOP; see the independent camera stream in
[CAMERA_MOTION.md](../CAMERA_MOTION.md). Invalid N122 data are not an accepted new target; direct
UNO input clears its movement request if required integer fields or
bounds are invalid. The same optional G field never authorizes a
movement on its own.

| Layer | Responsibility |
| --- | --- |
| Browser | One sampled operator snapshot → signed body demand. Gamepad uses radial 0.35 dead zone / strength; touch uses discrete directions; keyboard uses held-key virtual steering (#59) with the same cap and full-deflection convention. No track mixing or motor-output ramp. |
| Host proxy | Same admitted operator, validates N122 shape/range for pilot permission, forwards demand; normalizes neutral to drive-only N122(0,0) and renews/clears the drive lease. |
| ESP32 | Bounded admission, opaque frame with latest-drive classification, canonical drive-only neutral; existing generation, ordinary queue and global STOP ordering. No mixing. |
| UNO | Decode signed body demand, calculate one bounded signed track pair, pass both through existing manual ramp and optional straight heading assist; the stock driver consumes the two ramped targets. |

The old raw N120 two-track command, G behavior, CLI and legacy commands
continue to work unchanged. The experimental browser now sends N122 from
all manual profiles and uses Arcade as the only DS4 scheme; old independent
gamepad preferences are removed, **not restored to another mode**. Deploy
the new cockpit only with matching updated ESP32 and UNO firmware; an old
UNO cannot execute N122 and an old ESP32 will reject it. This is separate
from retaining old low-level N120 compatibility and is why this is a
separate reviewable PR.

The codec remains the existing JSON over 9600 baud, 8N1. An ordinary
keyboard forward command at selected 50% cap formerly serialized as
49 bytes with N120 and now 33 bytes with N122 (approximately 51 ms vs
34 ms serial wire time, before scheduling). The existing 95-byte limit
and single-writer rules still apply. The Bitproto work (#28) can encode
these two bounded signed fields and the per-command flag independently
from the mixing/dispatch policy; this PR does not change codec or baud.

## Mixer and input compatibility

For validated inputs f,t, compute radius = min(1000, rounded sqrt(f²+t²))
and scale the **pair** (f-t, f+t) by radius/(|f|+|t|), then convert to the
0–255 PWM range with symmetric integer rounding. Thus both requests
remain bounded; the outer track retains radial demand. Magnitude is
calculated by a bounded integer search, no continuous float sensor math,
no allocations in the mixer. The result is a *target*; existing
per-track PWM increase/decrease and reversal limits still apply. This
is the prior #56 math at permille resolution, with at most a one-PWM
quantization difference in the tested stick grid. There is no abrupt
sector transition in the DS4 Arcade input and no minimum sustainable
motor PWM assumption.

Keyboard/touch forward, reverse and pivots retain their old signs.
Touch and fully deflected virtual keyboard diagonals use forward-to-turn
ratio 3:1, preserving the old
2:1 full/half inner/outer pair to within one PWM code (old inner-pair
floor versus uniform nearest rounding); all 0..255 selected caps were
verified exactly. Specifically the reverse diagonal keyboard/touch
buttons preserve their original rear-path steering convention (back-left:
negative forward, positive turn); this is distinct from the continuously
steerable gamepad's nose-yaw direction, where X-right always requests
nose-right even in reverse. No user mapping was silently inverted.
The keyboard virtual turn increases only while A/D is held and immediately
clears on release or cancellation; see
[the explicit input policy](../COCKPIT.md#virtual-keyboard-joystick-59).
The wire contract/mixer and existing physical ramp are unchanged.

The DS4 command still comes from the normalized radial left stick, and
its right stick still requests the existing camera direction. Sub-PWM
commands which were neutral in #56 remain neutral before transport
quantization. A body-component bucket (30 permille, roughly comparable
to a 15-PWM differential effect) replaces per-track buckets because the
browser must not run a duplicate mixer. Normal sends still wait the
same 150 ms minimum; neutral/STOP bypass it, and zero, sign or G changes
have distinct target keys. The gamepad bar is the requested radial PWM
cap; it is not feedback. The existing focus, profile, camera-center,
lost/stale session and neutral-rearm logic is unchanged.

## Verification

Host tests compile the actual integer UNO mixer and ESP neutral contract.
They compare against the previous float Arcade formula over an ordinary
stick grid, check gradual angular changes and symmetry, all discrete
directions/caps, neutral and actual manual-ramp behavior. The actual
browser script verifies G cancellation even for an intended turn too
small to change integer demand, 150 ms send pacing, all profiles, STOP,
focus, camera independence, and removal of the obsolete saved mode.
The proxy loopback checks ordinary N122/keepalive/neutral and release;
dispatcher host tests preserve latest coalescing across N120/N122 with
priority STOP. The existing AVR simulator checks tagged N122 and
ordinary turn, quantized drive neutral and retained N120 on the compiled
production firmware. These checks do not model real track dynamics,
encoder feedback, physical gyro sign or measured speed.

Build/run using the existing pinned entry points:
```sh
make test
make build TARGET=uno
make build TARGET=s3 DUMMY=1
make build TARGET=wrover DUMMY=1
tools/test_uno_simavr.sh
tools/test_uno_camera_simavr.sh
tools/test_uno_led_simavr.sh
tools/test_uno_peripheral_simavr.sh
```

Baseline `3cce3b7341af` (UNO unchanged since #54), with pinned AVR core
1.8.6, CLI 1.2.2, FastLED 3.6.0 and Servo 1.2.2:

| | Baseline | This change | Delta |
| --- | ---: | ---: | ---: |
| Flash (32,256 bytes max) | 27,672 | 28,738 | +1,066 |
| Static SRAM (2,048 bytes max) | 1,039 | 1,039 | 0 |
| SRAM remaining for stack + heap | 1,009 | 1,009 | 0 |

Both pinned ESP32 core 3.2.1 dummy-configuration builds also compiled:
S3 1,112,246 bytes flash / 59,464 static RAM, WROVER 1,147,954 / 59,704.
The local full suite returned 58 pytest passes and the JavaScript suite
passed; all four normal simavr scripts (UNO command/state, camera, LED,
peripherals) and the Chromium headless-shell browser smoke passed.

These are compiled resource counts rather than physical loop timing or
stack/heap high-water measurements. Existing automatic Windows CI and
manual platform workflows are unchanged. No physical movement, firmware
upload, velocity calibration, or hardware measurements were performed.
