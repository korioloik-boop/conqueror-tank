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

## Directional cockpit waypoint smoothing (#45)

The owner observed visible jerks in both camera axes while moving the mouse.
This is distinct from the idle tilt twitch in #40; the LED refresh fix in #43
has its own [timing evidence](LED_REFRESH.md). No physical cause has yet been
established. Review of the cockpit found two reproducible software contributors:

- A mouse event needed at least 2 pixels on one axis to renew a 180 ms intent.
  A high-poll-rate mouse can deliver repeated 1-pixel events, so the old logic
  discarded otherwise deliberate slow movement. Each axis now accumulates
  short-window signed deltas, establishes direction at the same two-pixel
  threshold, and also renews an established direction with matching small
  events. A lone small event after inactivity does not initiate a direction;
  magnitude does not set speed and intent still expires after 180 ms.
- Directional absolute targets previously advanced 6/7 degrees every 150 ms
  (nominal 45°/s). The UNO planner brakes toward each absolute target; its
  nominal full-speed braking distance is 3°. Even perfectly paced small
  waypoints can repeatedly induce braking before the following waypoint arrives.
  Sustained directional movement now gets **one** additional 3° of target
  headroom after renewed input, with all subsequent increments unchanged.
  A short one-tick impulse or a second tick with no new mouse input gets no
  added lead. Arrow/gamepad direction uses the same planner, and gamepad lead
  requires a fresh poll. Inactivity, reversal, Center, loss of focus/capture
  and link reset clear the directional bookkeeping; the last transmitted
  target still settles and holds as before. This adds at most 3° to the final
  requested target per uninterrupted direction; it never increases the
  commanded velocity limit, send frequency or mechanical range. Touch absolute
  targets and Center remain unchanged. Targets are still not measured positions.

An ordinary host replay through the actual production `CameraMotion.h` with
20 ms updates used the previous and new targets for both axes from 90°:

| Target sequence (first four 150 ms ticks) | Old | New sustained |
| --- | --- | --- |
| Absolute angle | 84, 77, 70, 63 | 84, 74, 67, 60 |
| Steady replay minimum estimated trajectory speed | 36–38°/s | 45°/s |
| Below-cruise updates in 36-sample steady window in each axis | 3–4 | 0 |

The replay uses independent 0/20/40 ms delivery phase and optionally ordinary
20 ms variation in alternating packet arrivals. It checks the real fixed-point
planner's velocity, acceleration, pulse bounds and mechanical limits, not a
physical servo. The browser test checks the actual new input and target sequence,
short impulses, direction changes, capture loss and limits. No UNO firmware,
UART/JSON/baud, camera speed/acceleration or motor/lease logic has been changed
in this patch; the embedded ESP32 cockpit is regenerated from the modified
page. `make test` verifies the browser and host replay.

This targets the specific intermediate-waypoint and mouse sampling effects.
Actual command-delivery delay, missed main-loop ticks (see #34), LED interrupt
interference (see #40), power supply noise, load and servo backlash remain
possible independent contributors. The owner should compare continuous slow
and fast mouse input in both axes while stationary, and compare the ordinary
Center movement, which does not use this browser directional waypoint path.
Keep the same supply/camera load and existing limits, no track movement, and
note whether a repeated pause occurs despite continuous input or also on Center.
Do not expand the mechanical range. The physical jerk remains unverified until
the owner's comparison; #45 should stay open until then.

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
