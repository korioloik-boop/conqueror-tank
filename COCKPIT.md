# Browser cockpit

The same self-contained page is served by the ESP32 and host proxy. No CDN,
external fonts, app installation or private photographs are used. The camera
image is central; a small SVG compass of the robot sits in its top-right corner.
The compass shows pan only: tilt has no on-screen indicator. A side arrow lights
while a pan direction is requested, and the sector dims when the angle is unknown.
It displays **last requested** absolute position or direction, not feedback
from the servos. A new page or a directional move has unknown absolute angles.
**Center** and touch sliders request absolute N5 angles; manual direction
works without a guessed browser heading. The tilt range is 30–110°; pan
0–180°. The UNO owns the bounded accelerated nominal 45°/s camera trajectory.
Mouse/arrows and right stick send a renewable [N123 two-axis direction](CAMERA_MOTION.md#manual-camera-arcade-intent-61),
not repeated angle targets or speed commands. Release brakes and holds locally;
a still-held drive intent is independent.

## Session

One active cockpit, no spectators. Click **Disconnect** to release live access.
A rejected tab displays **SESSION BUSY** and never retries on its own; after
the previous operator disconnects, click **Retry session**. A new session starts
with fresh input and no command replay. See [session details](SESSION.md).

## Input profiles

Choose one at a time. Touch is the initial choice on coarse-pointer screens;
otherwise Keyboard. Changing profiles stops a running manual command; gamepad
reconnect or focus loss requires all sticks and buttons to return to neutral.
The STOP button and Space are available to the admitted operator. Stale video, lost socket,
page blur/hide and pointer capture/fullscreen exit clear pending input. The
existing motor lease remains, and the directional camera has a separate short
independent lease in the proxy, ESP32 and UNO.

| Profile | Movement | Camera |
| --- | --- | --- |
| Keyboard | W/S immediately select forward/reverse; holding A/D progressively increases a virtual turn request. +/− adjusts the selected PWM cap by 10 percentage points (initially 50%; zero stops). | Click Fullscreen, then deliberately click video to lock the mouse. Move mouse or arrows to choose direction. Wheel changes only the drive cap while locked; normal page scroll works outside capture. Escape releases and stops. |
| DualShock 4, Arcade | Standard left stick: Y sets forward/reverse, X sets turn. Both tracks vary continuously with the input outside the dead zone. | Standard right stick chooses direction, not camera speed. |
| Touch | Hold an arrow in Controls & settings; release or cancel to stop. +/− controls cap. | Absolute target sliders. |

In gamepad mode the vertical bar to the right of the compass shows the commanded maximum radial
PWM, returning to empty on neutral. For keyboard/touch it shows the selected
maximum PWM, not a speed/RPM measurement. All manual UI profiles send
[N122 normalized body intent](docs/manual-motion-intent.md); the UNO owns
the paired-track mixer and existing ramp. Analog drive updates and
directional camera renewals and latest slider commands use roughly 150 ms to avoid
flooding the 9600-baud UART. A neutral release and STOP bypass that throttle.
Ordinary release of N122 sends drive-only neutral; N123 has its own camera-only
neutral. N100/N110 remains a global STOP. N120 remains available as a backward-compatible low-level command; the
independent DS4 scheme is removed from this experimental cockpit only.

### Input snapshots and normalization (#45)

The input organization follows the useful read/update concepts in PlayCanvas's
[FirstPersonController](https://github.com/playcanvas/engine/blob/c76b6ff5c608484d46be0047803697ef97634b68/scripts/esm/first-person-controller.mjs):
separate per-device input state, reading a snapshot at the update boundary,
normalized movement vectors and radial stick dead zones. This is a local
implementation of those ideas, not a PlayCanvas engine dependency or a copy
of its controller. Game-character rigid-body, damping and virtual camera
physics are not suitable here: the UNO remains responsible for its physical
servo and motor trajectories, with no additional software inertia.

- WASD reads held keys into independent forward and virtual-turn axes;
  opposing keys cancel their axis. Forward/reverse and key release remain
  immediate. Only a **held steering request** increases over time (see below);
  there is no additional physical-motion ramp or key-repeat dependency.
- Pointer-lock mouse displacement, arrow-key look intent, pending touch angles
  and gamepad look intent each retain separate state. The selected profile's
  existing 150 ms camera tick reads a snapshot once. Arrow direction has
  priority on the same axis only. The short mouse displacement window from
  #45 is retained, but the browser no longer generates intermediate angles
  or a braking lead; touch still consumes the latest absolute angle.
- Each standard gamepad poll copies axes and button states before deriving
  button edges or direction. The left stick uses the circular 0.35 dead
  zone and rescales radial magnitude for proportional maximum PWM. Arcade drive
  mixes the two stick components continuously (see below). The right stick uses the same radial dead
  zone and an eight-way direction, not magnitude-scaled camera speed; a tiny
  orthogonal component does not unintentionally activate the other axis.
  Both active camera axes retain the UNO's fixed per-axis limit of 45°/s.
- DS4 now has only Arcade movement and right-stick camera directions.
  The previous independent-track preference is ignored and removed.
  Re-arming requires both stick pairs to return inside their radial dead zone
  (including combined diagonal displacement), other axes and every button
  neutral. Stale pad look snapshots are discarded at the neutral gate.
  An exceptional direction outcome requires only the camera stick to
  re-arm; drive release and STOP remain available.

All focus, profile, pointer capture, session loss and STOP handling clears
pending input as before. A 150 ms rate limit applies to intermediate keyboard
turn-intent updates; ordinary key edges remain immediate. No new physical
motion model, firmware speed or mechanical calibration is introduced. Host tests exercise
actual browser handlers, radial boundary/diagonal cases, copied pad snapshots,
body-demand mapping, STOP/re-arm and independent camera direction/neutral. Physical
controller behavior still requires the owner's ordinary stationary comparison.

### Continuous Arcade drive (#55 / #57)

The previous simplified mode rounded the left stick direction to eight sectors.
Crossing a sector boundary immediately changed an inner track from full to
half PWM. #55 implemented continuous Arcade, inspired by WPILib's
[DifferentialDrive::ArcadeDriveIK](https://github.com/wpilibsuite/allwpilib/blob/v2026.2.1/wpilibc/src/main/native/cpp/drive/DifferentialDrive.cpp).
#57 moves the same radially scaled mixing law into UNO. The browser sends
dimensionless signed forward/turn demand; it no longer sends track geometry.
Within 10 degrees of straight up or down the stick means exactly straight;
steering starts from zero at that edge.
A gentle rightward deflection while moving forward progressively reduces
the right track without the old sector jump; X alone requests rotation.
There is integer transport/PWM rounding and 150 ms analog coalescing.
The requested values are duty cycle, not measured speed.

DS4's sole Arcade scheme retains the right-stick camera mapping. Touch
retains its discrete directional geometry; the keyboard retains the same
geometry at full virtual deflection and the same selected cap, through the
same body-intent contract. No additional motor-output smoothing or minimum
duty is added.
Neutral or STOP bypasses the analog send throttle as before. If the optional
[gyro assistance](docs/manual-heading-assist.md) is enabled, the browser sends
G only for explicitly straight forward/backward input, before transport
quantization; a deliberate turn omits it even when rounding would make
the paired PWM equal. The actual tracked chassis response still requires
an owner hardware check.

### Virtual keyboard joystick (#59)

Inspired by WPILib's
[KeyboardJoystick](https://github.com/wpilibsuite/allwpilib/blob/v2026.2.1/simulation/halsim_gui/src/main/native/cpp/DriverStationGui.cpp),
we keep the held-key state separate from the requested motor demand.
Unlike the simulation's decaying axes, this cockpit never retains a virtual
steering request after its source is released.

- **W/S:** immediate selected forward/reverse cap. No UI acceleration
  filter; the existing UNO ramp still controls actual duty-cycle changes.
- **A/D:** a new effective steering direction starts at 10% of its available
  turn amplitude and reaches 100% of that amplitude linearly in 300 ms of
  held input. The internal constants `KEYBOARD_TURN_START` and
  `KEYBOARD_TURN_RISE_MS` describe the input response, not motor speed.
  The timer checks every 50 ms and submits intermediate changed targets
  no more often than 150 ms, without a catch-up burst; key edges and cap
  changes retain immediate submission. A busy browser can delay an intermediate
  update; the elapsed-time calculation never creates a sequence of late targets.
  A pending turn last updated 1500 ms or more ago is stale: stop and
  require fresh key input instead of sending a new body demand.
- With W/S held, full A/D deflection is limited to the old 3:1 forward/turn
  body-vector ratio (approximately 2:1 outer/inner track target), with the
  same selected radial cap. A/D alone requests a pivot with its magnitude
  increasing to the cap. The established keyboard rear-path steering remains:
  S+A requests nose-right while reversing, unlike the gamepad's nose-yaw
  convention. Neither convention changes the command protocol.
- Releasing A/D returns to zero turn on that event; releasing the last
  movement key sends STOP immediately. Opposing directions cancel their axis,
  and a new or reversed effective turn starts fresh. No decaying residual
  input or old timer tick may restart movement. Explicit gyro assistance
  stays off while either A/D key is held, even when both cancel or a very small
  input would round to zero turn.
- Ctrl/Meta/Alt/AltGraph combinations and IME composition cannot issue drive
  commands. If keyboard piloting was active, they release the held keys, as if
  the operator let go, without intercepting the native shortcut. Focusing an
  editable control does the same. Neither is a STOP: a running Line, Obstacle
  or Follow mode and mouse capture continue. Page blur/hide and link/profile
  changes still stop everything.
  A repeated key event after a reset cannot rearm motion; a fresh key press
  is required. Space remains the explicit unmodified global STOP shortcut.

This is virtual input shaping, not a velocity estimate or another physical
acceleration/deceleration controller. Gamepad, touch, camera, bridge,
UNO, lease and wire contract remain unchanged. Actual perceived steering
response requires owner verification.

Standard DualShock button mapping: **Square/B3 is index 2** (Center); Triangle
(index 3) stops immediately; Circle and Options are STOP aliases; Cross takes
a snapshot.
All button actions are edge-triggered and a held button cannot re-arm on
reconnect. `?gpdebug=1` (append `&gpdebug=1` if needed) displays actual browser
axes/buttons. Unmapped controllers are displayed but cannot issue commands.
Windows/Android Bluetooth and browser permissions can differ; a real controller
must still be checked with this debug panel. Browser support for Gamepad,
Fullscreen and Pointer Lock may depend on secure contexts/permissions. If
capture is unavailable use the explicit touch or standard gamepad mode.

## Diagnostics

Toggle **Diagnostics** in the header or append `diag=1` to the URL. The panel
compares capture/send and receive/presentation-opportunity FPS, windowed
ESP send-age p95 bucket, internal heap/PSRAM, STA signal and link state.
Expanded detail also reports independent control receive/admission ages and bounded outbound queue/drop counters; healthy video alone does not establish a healthy control connection. See [network delivery](NETWORK_DELIVERY.md). The active session can query the device. The proxy
forwards the existing bounded `/video-diag` read and keeps its token server-side.
On the camera's own page the poll is same-origin; when reaching the camera
cross-origin from another arbitrary web origin, browser policy may leave
device-only fields unavailable. Viewer metrics continue to work. A closed
panel does not poll the device. See [field definitions](VIDEO_DIAGNOSTICS.md).
The mock reports clearly labeled synthetic telemetry, not measurements.

## Verification

Run `python tools/firmware.py test`. The real embedded script is tested in a
DOM/event double for stale video, profile switches, speed cap and analog
mapping, explicit capture, focus loss, mouse magnitude-independent directions,
servo limits, controller disconnect/neutral and diagnostic counters. Loopback
HTTP tests check the authorized diagnostic forwarding and bounded errors.
The local mock `python tools/mock_tank.py` serves the cockpit at
`http://127.0.0.1:8080/?diag=1&gpdebug=1` with synthetic frames/telemetry and
logs synthetic websocket commands. It never connects to real hardware.

`python tools/video_browser_test.py` checks the video itself in an installed
Chromium: decoding, frozen and interrupted streams, reconnection and cleanup.
See [video test coverage](docs/video-test-coverage.md).

Optional real-browser integration: use an installed Chromium headless-shell
binary with `python tools/cockpit_browser_smoke.py --chrome PATH` (optionally
`--screenshots build/ui-smoke`). This launches only a synthetic loopback robot,
without physical controller, camera or motor access. Chrome 159 passed the
direct/proxy views, desktop and emulated portrait phone, trusted fullscreen
and pointer capture, keyboard and synthetic standard DS4 controls in this
check. Actual Windows/Android controller mapping remains a hardware check.
