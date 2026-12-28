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
even after N5. Touch sliders and Center retain N5. Mouse/arrow and right-stick
direction use N123 below. Explicit N5/N106 replaces any active two-axis
directional request; neutral N123 does not cancel an already requested absolute
position. The UI shows requested position or direction, never SG90 feedback.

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

## Manual camera Arcade intent (#61)

The browser now sends one compact signed two-axis request on its existing
150 ms camera tick instead of calculating successive absolute waypoints:

```json
{"N":123,"D1":-1,"D2":-1}
```

| Field | Logical meaning |
| --- | --- |
| N | 123: renewable two-axis manual direction |
| D1 | pan direction −1 / 0 / +1 (right / hold / left) |
| D2 | tilt direction −1 / 0 / +1 (up / hold / down) |

Both values must be whole-valued JSON numbers in −1..+1
(`1`, `1.0` and `1e0` denote the same integer; fractions, booleans and strings are rejected). No magnitude, target angle, PID,
velocity unit or automatic behavior is sent. UNO advances each requested
axis toward its own calibrated limit with the **same** 45°/s ceiling and
400°/s² acceleration at nominal 20 ms updates. An axis that
was following a direction and now gets zero selects its current braking
endpoint in full fixed-point precision. Zero does not touch an axis that is
still moving to an explicit N5/N106 position, so panning during Center lets
tilt finish centering. Both zeros end manual direction on both axes. At nominal full
cruise the planned deceleration is 105 position units (2.1 degrees) over
six ticks to rest; this is a planner property, not a guaranteed hardware
stop distance or actual servo speed. At an endpoint the existing planner
brakes before the bound. Direction changes retain the existing smooth
reversal and no missed-tick catch-up rule. Servo channels remain attached.

There is no need to set Center before accepting manual direction: the UNO
already owns the internal position estimate. While directional input is
active, the cockpit displays the last requested signs as arrows and dims
its old position indicator. After release the angle of each axis moved
this way remains unknown (`—`) until an explicit N5 request; nothing is inferred from time,
UART admission or a servo acknowledgement. Center and touch sliders still
request absolute calibrated positions. N106 remains compatible.

The browser emits one compact frame at about 150 ms while held, and an
explicit all-axis neutral on release. The mouse short-window threshold and
180 ms activity window, arrow precedence and right-stick radial/eight-way
mapping are retained. The ESP32 owns the same admitted operator, bounded
queue and command status. It coalesces pending direction, discards pending
N123 older than 300 ms, and has an independent 500 ms camera-intent lease.
The host proxy has its own 450 ms camera lease (100 ms polling). The UNO
has a 600 ms directional fallback lease; drive keepalive, read-only queries,
LEDs and plain connection heartbeats do not renew it. Each layer waits for
fresh explicit operator input, not a stale queued waypoint. Nominal timers
and wire service are not measured stop latency.

- Ordinary WASD/left-stick/touch-drive release is now a priority domain-only
  canonical N122(0,0), not N100; it cannot cancel active camera direction.
  N123(0,0) similarly does not stop or renew the motor stream.
- Global N100/N110 STOP, focus/fullscreen/pointer-capture loss, video/session
  loss, profile change, explicit Center and pad disconnect clear old input.
  The transport revokes both domains on admitted-session close. N100/N110
  stop **directional** camera mode; legacy finite absolute N5 motion remains
  as previously requested. A failed neutral submission closes the session.
- On normal input expiry the separate local lease brakes both camera axes.
  A fresh held-pad session requires neutral re-arm; no stale samples replay.
  A camera-only direction failure gates only the right stick. Drive release
  and STOP stay responsive. An already accepted absolute N5/N106 is not
  cancelled by an older directional lease or directional neutral.
- The 95-byte frame bound, 9600 8N1 UART and eight-frame ordinary inbox stay
  unchanged. Two reserved latest neutral slots prevent normal release from
  being blocked by unrelated commands. N123 needs no per-renewal UNO reply;
  ESP admission status is not position feedback. See [dispatcher policy](docs/command-dispatch.md).

### Verification on the experimental stack

Against the #59 stacked baseline (same UNO as #57), pinned AVR compilation
reports 29,408 / 32,256 bytes flash (+670) and 1,048 / 2,048 static SRAM
(+9), leaving 1,000 bytes for heap/stack. This is not a runtime memory
measurement. Both S3 and WROVER compile-only builds, the real host planner,
ESP dispatcher, browser and loopback proxy regressions were exercised. An
ordinary simulated AVR camera run observes both PWM channels progressing on
N123, continuing across N122 neutral, braking/holding on N123 neutral and
global STOP, then returning on N5 Center. These are commanded pulse widths,
not physical motion or confirmation that the observed jerk is fixed.

Future Bitproto can encode the same two independent signed ternary fields
(`pan_direction`, `tilt_direction`), with the neutral pair explicit and lease
semantics unchanged. Absolute N5 remains a separate command; no codec or
baud change is included. This experimental stacked branch needs matching
ESP32 and UNO builds; older firmware does not understand N123.

## Historical directional cockpit waypoint smoothing (#45)

The earlier browser-only patch is recorded below for comparison. Its
short-window mouse sampling was retained; #61 replaces its absolute
6/7-degree waypoints and one-time braking lead with local UNO direction.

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
physical servo. The historical browser test checked the then-current input and target sequence,
short impulses, direction changes, capture loss and limits. The #45 patch changed only the browser; this historical replay remains a
regression comparison. #61 changes the matched firmware as described above.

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
time: directional renewals, exact braking/hold, lease, absolute override, simultaneous updates, boundary and rollover handling, missing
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
after N5, ordinary N123 direction/renewal, independent drive neutral,
N123 neutral and global STOP, and progress within the nominal rate ceiling. It runs in the existing optional Linux firmware CI job; automatic
CI remains Windows-only. The simulator cannot verify servo torque, load,
gear friction, supply stability or actual angle.

With the pinned AVR toolchain after IR removal and the manual motor
ramp were merged, baseline main used 26,992 / 32,256 bytes flash and
1,065 / 2,048 static SRAM. The camera change with the 45°/s setting
uses 27,168 bytes flash (+176) and 1,080 static SRAM (+15); this leaves
5,088 bytes flash and 968 bytes for stack/heap at runtime. Static SRAM
is not measurement of runtime memory usage.
