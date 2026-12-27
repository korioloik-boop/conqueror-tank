# Camera pan/tilt on the UNO

The camera uses two independently attached Servo channels (pin 10 pan,
pin 11 tilt). A command changes a destination, not the physical position at
once. Both channels are advanced on the same 20 ms main-loop update after
normal command/STOP handling. There are no waits, heap allocations or
catch-up loops in this scheduler. The PWM library keeps both channels
attached at the final position, so they continue holding rather than being
released after 500 ms. Other pre-existing blocking operations, including
sensor I/O, can still slow the loop; a delayed tick never jumps ahead.

## Calibration and compatibility

The default firmware limits are:

| Axis | N5 D1 | Range | Center |
| --- | --- | --- | --- |
| Pan | 1 | 0–180° | 90° |
| Tilt | 2 | 30–110° | 90° |

The tilt range retains the conservative limits in the original N106
camera control, now enforced on all command paths. **These are software
defaults, not verified mechanical end stops.** Replace the four calibration
constants in `ConquerorCar_Driver_20220311/CameraMotion.h` with narrower
limits for the actual mount. Both axes must include 90° and never extend
past 0–180°. The interpolation uses the Servo library's existing default
pulse interval; no wider pulse interval is introduced.

`N5` retains integer absolute angles: D1 = 1 (pan), 2 (tilt), or 3 (both);
D2 = requested angle, clamped to each axis's envelope. Invalid IDs and
missing/non-integer angles are ignored. `N106` retains 10-degree increments
and center command; increments operate from the current requested target
even after N5. Touch sliders, mouse/keyboard direction and standard gamepad direction send
N5 targets without changing the protocol. Releasing input settles to and
holds the most recent target, not a continuous velocity command. The UI
position is the requested angle, not actual feedback from the SG90.

`Speed` (45 by default) and `Accel` (8) are compile-time tunables: position
is represented in 1/50-degree units and one tick is 20 ms. Defaults are
exactly 45°/s maximum commanded speed on both axes and 400°/s² acceleration
at the nominal tick rate. No runtime speed slider is introduced. A slower
loop or smaller target increments may reduce actual commanded speed. The scheduler interpolates
microsecond pulses from the estimated position, brakes before a stable
target, and decelerates before reversing. A sudden retarget inside its
braking distance may be passed temporarily while braking, but the
mechanical envelope remains enforced. Servo speed/actual angle under load
are unknown without feedback. Physical boot position is unknown; startup
still commands the calibrated center as before.

The holding torque of two always-attached servos can increase idle current
and heating. Mechanical travel, mounting, actual current and temperature
must be checked by the owner on stationary hardware. Build and tests are
not physical validation. Do not expand any limit beyond the mount's safe
range. No motion is actuated by the development tests.

## Tests

`make test` runs the production fixed-point implementation with injected
time: simultaneous updates, boundary and rollover handling, missing
ticks, clamping, incremental/absolute input, randomized target changes,
speed/acceleration invariants, exact 45°/s steady cruise on both axes at
20 ms ticks, target convergence and hold.
`make build TARGET=uno` checks the real AVR compiler and memory usage.

For CPU-level integration on Linux, also run
`tools/test_uno_camera_simavr.sh` (same dependencies as the existing
`tools/test_uno_simavr.sh`). It observes the actual compiled UNO's two
virtual camera servo pin pulse widths during synthetic serial commands.
It checks both channels emitting/holding, intermediate movement,
calibrated endpoint behavior, ignored invalid requests, N106 nudges
after N5, and progress within the nominal rate ceiling. It runs in the existing optional Linux firmware CI job; automatic
CI remains Windows-only. The simulator cannot verify servo torque, load,
gear friction, supply stability or actual angle.

With the pinned AVR toolchain after IR removal and the manual motor
ramp were merged, baseline main used 26,992 / 32,256 bytes flash and
1,065 / 2,048 static SRAM. The camera change with the 45°/s setting
uses 27,168 bytes flash (+176) and 1,080 static SRAM (+15); this leaves
5,088 bytes flash and 968 bytes for stack/heap at runtime. Static SRAM
is not measurement of runtime memory usage.
