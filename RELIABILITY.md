# Reliability fork: implementation and test guide

Base: JaneAdora/conqueror-tank commit 00ad42af75beb6997e7f3e7ebb15cf596ef8680f.
This branch is a development candidate, not an assurance of safety. No firmware
has been flashed and no hardware has been operated in preparing these changes.

## What changed

- Independent ESP32 video capture/send timestamps and frame watchdog, a separate
  status endpoint (`/health` on port 80 within an admitted session), repeated camera init attempts,
  bounded camera settings, matched framebuffer lifetimes and stream errors that
  close rather than leaving a broken HTTP stream open. Complete ESP restarts are
  a final recovery step when a capture or send cannot progress; restart behavior
  needs real camera validation.
- Browser parses bounded-length MJPEG parts, counts succesfully decoded JPEGs and
  marks/reconnects stalled or broken video. It stops renewing motor motion when
  video, focus, visibility or link is lost. No old command is replayed on reconnect.
- One admitted cockpit operator; video, HTTP and WS share a document SID.
  An extra connection cannot issue commands or take over. Browser and timed
  CLI still send explicit N121 keepalive only when motion is intended;
  connectivity heartbeats and telemetry cannot renew movement. N100 remains
  an explicit STOP for the admitted controller. ESP, proxy and independent
  UNO drive leases remain. See [session lifecycle](SESSION.md).
- The UNO now initializes and stops with TB6612 STBY low, bounds and
  resynchronizes the UART command parser, and avoids unbounded dynamic serial
  input. Its short lease is checked even during old blocking servo delays.
  N5 camera commands no longer overwrite the motor mode. The ultrasonic wait is
  capped at 12 ms and repeated telemetry uses a 200 ms cache; no echo preserves
  the existing 150 cm reporting convention for compatibility. The sole proxy viewer
  uses one distance poll. A missing echo is **not proof** that the way is clear.
- The MJPEG parser limits header/frame sizes and rejects invalid JPEG markers;
  the sole operator retains at most one waiting frame in the optional proxy.
  Upstream read and downstream write deadlines remain. Closed control/stream
  sockets drain before admitting a different session; the front door closes both forwarding tasks.
- Removed AVR `sprintf` formatting from numeric sensor replies, preserving
  the brace/tag wire format and recovering flash space. The build pins the known
  library versions and size flags.

Timing (software deadlines, not a certified stopping time): browser explicit
renewal 150 ms; for manual N122 driving proxy expiration 600 ms, ESP32 700 ms and
UNO 800 ms; for modes and legacy movement 1500, 1600 and 1800 ms. A pause of up
to about 450 ms in the network therefore does not stop manual driving. Actual
motor stopping time is not measured.
Legacy TCP app heartbeat may renew only its own currently active lease.
An arbitrary old client that sends a one-shot movement and keeps a connection
alive without N121 will stop when the lease expires. The paired updated UNO, ESP,
deck and CLI are required; do not assume mixing old and new firmware is safe.
Networked autonomously selected modes also expire without a pilot; locally
selected legacy IR/button modes retain their original behavior. The stock
ultrasonic/IMU and local autonomy algorithms were not validated on hardware.
Avoid public Internet exposure of raw control endpoints: the local hotspot is
password protected but intentionally retains the original no-token app protocol.
The host proxy is loopback-only by default; use trusted LAN front door or a
private authenticated network, not an unauthenticated public port forward.

## ESP32 watchdog diagnostics

The authenticated, admitted-session `/health` keeps the video age/error fields and adds `ws_clients`,
`ws_rx_age_ms` (time since the last WebSocket handshake/received frame; zero
when no tracked WebSocket is connected), and `last_watchdog_reset`. A normal
control disconnect disarms the network watchdog when its last client leaves;
the existing pilot/UNO leases remain responsible for motor stop. Session expiry
is independent of video and HTTP activity.

| Last application watchdog reset | Meaning |
|---|---|
| `capture_timeout` | Stream was waiting for a fresh camera frame longer than the frame deadline. |
| `send_timeout` | A fresh frame was acquired but its delivery did not finish in time. |
| `camera_errors` | Three consecutive null camera buffers (including still requests). |
| `net_timeout` | A WebSocket was still tracked, but the server saw no network progress for the network deadline. |
| `server_start` | An HTTP server did not start after repeated attempts. |
| `none` | No retained application watchdog marker for this boot. |

If the page, video or control server does not start at boot, or starts without all
its routes, only that server is retried every 5 s; Serial names it and the error,
and `/health` counts attempts in `server_retries`. After six failed retries the
board restarts, but only after 30 s without an operator and not twice in a row:
if the restart did not help, it keeps retrying with the servers that work.

The marker survives the deliberate software reboot in RTC memory, not loss of
power. It is not a diagnosis of a task watchdog, brownout or kernel panic.
Each stream starts a new generation. Capture and delivery have independent
budgets (currently 8 s per phase); the network timeout is 20 s. A successful
send starts the next capture budget. Heartbeats never extend a video deadline,
and stale frame timestamps count as errors but not fresh frames. At exactly
the deadline a task still has time to publish progress. A watchdog poll samples
the clock and state under one short lock; no driver, socket or log call runs
inside it. Unsigned 32-bit age subtraction supports a `millis()` wrap between
events; the independent loop task watchdog guards prolonged absence of polls.

The portable suite exercises this same state machine with a controlled clock:
timer wrap, independent phases, duplicate frames, reconnect/new generations,
and a forced two-thread interleaving between HTTP progress and watchdog sampling.
It does not emulate camera or Wi-Fi hardware or verify real reboot retention.

## Hardware profiles

The build target chooses a distinct set of pins in
`esp32-cam-sta/board_profile.h`:

| Camera board | Camera pin profile | UART RX/TX | Status LED |
|---|---|---:|---:|
| ESP32-S3 (ELEGOO S3 camera) | S3-EYE | 3 / 40 | 46 |
| Original ESP32-WROVER (ELEGOO 2021 camera) | M5STACK_WIDE | 33 / 4 | 13 |

WROVER source verified from ELEGOO's official
[ESP32-WROVER-Camera.zip](https://github.com/elegooofficial/ELEGOO-Conqueror-Robot-Tank-Kit/blob/main/ESP32-WROVER-Camera.zip),
SHA-256 `1b35504296698436ee9b9d7a9a1296a05bf764344b518555a980eb3f418a52e6`.
The original active define is in CameraWebServer_AP.cpp; UART and status LED
are in ESP32_CameraServer_AP_20210107.ino. It does **not** use the generic
WROVER_KIT pin map. The S3 source map is inherited from upstream's verified S3-EYE
selection. Both builds below assume the indicated memory profiles; check physical
module flash and PSRAM before any upload. Motor MCU build is for the TB6612
shield and ATmega328P UNO R3; DRV8835 is not supported by this build.

## Reproduce the builds and tests

See [BUILD.md](BUILD.md) for native Windows, Linux and macOS instructions. The
root Makefile and portable Python entry point use the same pinned board profiles
as CI. The legacy shell setup/build entry points are compatibility wrappers.
Host tests and simavr do not flash hardware. ESP CI builds use isolated dummy
settings and no real credentials. Do not publish local ESP binaries with secrets.

### Tests and what they actually cover

- `tests/test_tankctl.py`: original command formatter/reply/URL unit tests.
- `tests/test_robustness.py`: malformed and split MJPEG parts, single-operator
  refusal across direct/proxied connections, control/stream/HTTP ownership,
  explicit handoff without replay, pilot expiry and gzip deck equality. The
  camera is a loopback mock, not real silicon.
- `tests/operator_session.cpp`: production ESP32 session state with a host
  clock/mutex; admission, drain, legacy exclusion and generation protection.
- `tests/leases.cpp`: portable tests of the exact lease code included by the
  embedded builds, including timer rollover and expiration not restarting motion.
- `tests/deck_state.js`: actual inline browser script tested with a small DOM
  and WebSocket double: refusal without takeover, no drive on stale video, pilot
  renewal, blur stop, stale-video stop, and no replay after reconnect. Optional
  real Chromium smoke uses two tabs and synthetic loopback video, not a physical camera feed.
- `tests/simavr_uno.c`: actual compiled ATmega328P ELF in **simavr**, virtual
  9600-baud UART messages and D3/STBY output. It tests safe idle startup, explicit
  movement, owner keepalive, telemetry not extending motion, expired lease not
  restarting motion, new explicit command after expiry, and emergency stop.
  The peripheral stub does not model a functioning real MPU6050 or motor driver.
  (The firmware reported MPU chip ID 0 in the CPU simulation.) PWM/current,
  gyro and sensor timing / electrical behavior are not physically verified.
- ESP32/ESP32-S3 firmware is compiled for both documented targets. No QEMU/Wokwi
  emulation of ESP32 camera/Wi-Fi or physical test is claimed.
- To regenerate the deployed browser page, run `tools/embed_deck.sh` after
  editing `deck/index.html`. The tests compare the decompressed bytes.

### UNO infrared removal and memory

The handheld IR receiver and remote-key handler are no longer part of the UNO
firmware. Pin mappings, optical line sensors, the onboard mode button, UART
command processing are unchanged by that removal. The IR handset and its
remote-only line-sensor threshold adjustments are intentionally no longer supported.
Rebuilds require FastLED 3.6.0 and Servo 1.2.2, not IRremote.

Actual UNO builds with Arduino CLI 1.2.2 and AVR core 1.8.6, using the same
profile and compilation flags from `tools/firmware.json`. The before build is
main at `a251bbb`; the after build uses a library folder containing FastLED and
Servo only (no IRremote):

| Measure (bytes) | Before | After | Saved/added |
|---|---:|---:|---:|
| Program storage used (of 32,256) | 31,236 | 26,214 | 5,022 saved |
| Static SRAM used (of 2,048) | 1,305 | 1,051 | 254 saved |
| Flash free | 1,020 | 6,042 | 5,022 added |
| SRAM remaining for stack + heap | 743 | 997 | 254 added |

Static SRAM usage is not runtime memory profiling. The extended stress and
failure-regression run on the historical `stage1-ir-removal` branch did not
complete. This change uses the ordinary current-main regression suite, not a
claim that the historical known failures have been fixed. Issue [#2](https://github.com/korioloik-boop/conqueror-tank/issues/2)
remains open: long-running runtime memory, fragmentation and stack high-water
comparison has not been verified. JSON changes are deferred.

Earlier local ESP builds with Arduino ESP32 core 3.2.1: S3 1,051,330 /
3,342,336 bytes program storage and 53,648 / 327,680 static RAM; WROVER
1,087,402 / 2,097,152 program storage and 53,896 / 327,680 static RAM. These
figures predate the later ESP changes.

## Commissioning

Do not flash an unknown camera revision or unsupported motor shield. Preserve
the original firmware and settings and use only the correct paired firmware.
Initially keep the tracks unloaded and the robot on a secure stand; no public
access or autonomous run. Verify that stop and connection loss de-energize
movement independently of the camera and that video recovers from interrupted
network and closed/reopened viewing sessions. Compare health counters and logs
if a freeze recurs; a still image can be legitimate, so use frame freshness
rather than comparing picture bytes. The local tests do not establish why a
particular stock camera froze. Do not rely on the robot's unverified obstacle
avoidance or use it near people, pets or obstructions.

Video performance: see [stage-by-stage FPS and memory diagnostics](VIDEO_DIAGNOSTICS.md).

Web cockpit controls: see [COCKPIT.md](COCKPIT.md).
