# Browser cockpit

The same self-contained page is served by the ESP32 and host proxy. No CDN,
external fonts, app installation or private photographs are used. The camera
image is central; the orientation diagram is an SVG illustration of the robot.
It displays **last requested** camera targets, not feedback from the servos.
A new page or disconnected link has unknown targets. Use **Center** (90° on
both axes) before directional camera input; touch sliders can also set absolute
targets. The tilt range is 30–110°; pan 0–180°. The UNO owns the bounded,
accelerated nominal 45°/s camera interpolation ([details](CAMERA_MOTION.md)).
Mouse and stick magnitude does not set camera speed. Brief direction requests
are converted to bounded N5 angle targets without catching up on delayed ticks.
Releasing input lets the firmware settle at the most recently requested target.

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
existing independent firmware and proxy pilot leases are unchanged.

| Profile | Movement | Camera |
| --- | --- | --- |
| Keyboard | WASD, combinations for diagonals. +/− adjusts the selected PWM cap by 10% (initially 50%; zero stops). | Click Fullscreen, then deliberately click video to lock the mouse. Move mouse or arrows to choose direction. Wheel changes only the drive cap while locked; normal page scroll works outside capture. Escape releases and stops. |
| DualShock 4, Arcade (default) | Standard left stick: Y sets forward/reverse, X sets turn. Both tracks vary continuously with the input outside the dead zone. | Standard right stick chooses direction, not camera speed. |
| DualShock 4, independent tracks | L/R vertical sticks drive their respective tracks with proportional PWM. | D-pad or shoulders for direction. |
| Touch | Hold an arrow in Controls & settings; release or cancel to stop. +/− controls cap. | Absolute target sliders. |

In gamepad mode the bar beside the chassis shows the commanded stick PWM (max
of both tracks), returning to empty on neutral. For keyboard/touch it shows the
selected maximum PWM, not a speed/RPM measurement. Both manual movement profiles
use the existing atomic N120 paired motor target and the UNO's ramp; no new
motor law or physical speed calibration is added. Analog drive updates and
directional/slider camera commands are coalesced at roughly 150 ms to avoid
flooding the 9600-baud UART. A neutral release and STOP bypass that throttle.

### Input snapshots and normalization (#45)

The input organization follows the useful read/update concepts in PlayCanvas's
[FirstPersonController](https://github.com/playcanvas/engine/blob/c76b6ff5c608484d46be0047803697ef97634b68/scripts/esm/first-person-controller.mjs):
separate per-device input state, reading a snapshot at the update boundary,
normalized movement vectors and radial stick dead zones. This is a local
implementation of those ideas, not a PlayCanvas engine dependency or a copy
of its controller. Game-character rigid-body, damping and virtual camera
physics are not suitable here: the UNO remains responsible for its physical
servo and motor trajectories, with no additional software inertia.

- WASD combines opposing key states into a normalized direction before using
  the same eight-way track geometry and selected cap. A diagonal does not
  increase the maximum PWM. Keyboard input is still applied on its normal
  key events; it is not delayed to a new game update timer.
- Pointer-lock mouse displacement, arrow-key look intent, pending touch angles
  and gamepad look intent each retain separate state. The selected profile's
  existing 150 ms camera tick reads a snapshot once. Arrow direction has
  priority on the same axis only. The short mouse displacement window and
  single braking lead from [camera smoothing](CAMERA_MOTION.md#directional-cockpit-waypoint-smoothing-45)
  remain unchanged; touch still consumes the latest absolute angle.
- Each standard gamepad poll copies axes and button states before deriving
  button edges or direction. The left stick uses the circular 0.35 dead
  zone and rescales radial magnitude for proportional maximum PWM. Arcade drive
  mixes the two stick components continuously (see below). The right stick uses the same radial dead
  zone and an eight-way direction, not magnitude-scaled camera speed; a tiny
  orthogonal component does not unintentionally activate the other axis.
  Both active camera axes retain the UNO's fixed per-axis limit of 45°/s.
- Independent-track mode deliberately retains independent **one-dimensional**
  vertical stick mapping. Normalizing the two track sticks as one vector
  would incorrectly reduce both at full forward input. D-pad/shoulder camera
  directions and all established standard button mappings remain intact.
  Re-arming requires both stick pairs to return inside their radial dead zone
  (including combined diagonal displacement), other axes and every button
  neutral. Stale pad look snapshots are discarded at the neutral gate.

All focus, profile, pointer capture, session loss and STOP handling clears
pending input as before. No new send timer, increased UART cadence, protocol,
firmware speed or mechanical calibration is introduced. Host tests exercise
actual browser handlers, radial boundary/diagonal cases, copied pad snapshots,
independent axes, STOP/re-arm and the existing camera waypoint sequence. Physical
controller behavior still requires the owner's ordinary stationary comparison.

### Continuous Arcade drive (#55)

The previous simplified mode rounded the left stick direction to eight sectors.
Crossing a sector boundary immediately changed an inner track from full to
half PWM. Arcade drive takes inspiration from WPILib's
[DifferentialDrive::ArcadeDriveIK](https://github.com/wpilibsuite/allwpilib/blob/v2026.2.1/wpilibc/src/main/native/cpp/drive/DifferentialDrive.cpp)
but adapts normalization to our existing circular dead zone: it mixes forward
and turn, then scales both targets together so the outer track's absolute PWM
remains the stick's radial strength. A gentle rightward deflection while
moving forward progressively reduces the right track without the old sector
jump; X alone requests rotation. There is still integer PWM rounding and
15-PWM-bucket/150 ms analog command coalescing. A perfectly diagonal input
can request zero on one side, with the other at the original radial cap.
The requested values are duty cycle, not measured speed.

Arcade is the new label for the existing default scheme (the stored
`simplified` identifier remains compatible). Independent tracks, touch,
keyboard and the right-stick camera mapping are unchanged. No extra
smoothing, squared input, minimum duty, new UART command or UNO logic is
added. The UNO remains responsible for its existing output ramp, and neutral
or STOP bypasses the analog send throttle as before. If the optional
[gyro assistance](docs/manual-heading-assist.md) is enabled, Arcade sends
the existing G flag only for an explicitly straight forward/backward input
(zero horizontal component after the circular dead zone). Any nonzero turn
omits the flag on the next normally paced target, even if both PWMs round
to the same value. The actual tracked chassis response still requires an
owner hardware check.

Standard DualShock button mapping: **Square/B3 is index 2** (Center); Triangle
(index 3) stops immediately; Circle and Options are STOP aliases; Cross takes
a snapshot. Change drive scheme using the explicit on-screen selector.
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
mapping, explicit capture, focus loss, mouse magnitude-independent targets,
servo limits, controller disconnect/neutral and diagnostic counters. Loopback
HTTP tests check the authorized diagnostic forwarding and bounded errors.
The local mock `python tools/mock_tank.py` serves the cockpit at
`http://127.0.0.1:8080/?diag=1&gpdebug=1` with synthetic frames/telemetry and
logs synthetic websocket commands. It never connects to real hardware.

Optional real-browser integration: use an installed Chromium headless-shell
binary with `python tools/cockpit_browser_smoke.py --chrome PATH` (optionally
`--screenshots build/ui-smoke`). This launches only a synthetic loopback robot,
without physical controller, camera or motor access. Chrome 159 passed the
direct/proxy views, desktop and emulated portrait phone, trusted fullscreen
and pointer capture, keyboard and synthetic standard DS4 controls in this
check. Actual Windows/Android controller mapping remains a hardware check.
