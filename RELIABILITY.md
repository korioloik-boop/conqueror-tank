# Reliability fork: implementation and test guide

Base: JaneAdora/conqueror-tank commit 00ad42af75beb6997e7f3e7ebb15cf596ef8680f.
This branch is a development candidate, not an assurance of safety. No firmware
has been flashed and no hardware has been operated in preparing these changes.

## What changed

- Independent ESP32 video capture/send timestamps and frame watchdog, a separate
  status endpoint (`/health?k=TOKEN` on port 80), repeated camera init attempts,
  bounded camera settings, matched framebuffer lifetimes and stream errors that
  close rather than leaving a broken HTTP stream open. Complete ESP restarts are
  a final recovery step when a capture or send cannot progress; restart behavior
  needs real camera validation.
- Browser parses bounded-length MJPEG parts, counts succesfully decoded JPEGs and
  marks/reconnects stalled or broken video. It stops renewing motor motion when
  video, focus, visibility or link is lost. No old command is replayed on reconnect.
- One active network pilot. Browser and timed CLI send an explicit N121 keepalive
  when motion is intended; connectivity heartbeats and telemetry cannot renew
  that lease. ESP and the host proxy enforce separate owner/timeout semantics.
  The UNO itself expires the drive even if the ESP32 is disconnected or wedged.
  N100 is an explicit emergency stop from any authenticated client (or anyone on
  the legacy password-protected hotspot); only the active pilot's departure
  stops its drive. An inactive spectator leaving does not interrupt the pilot.
- The UNO now initializes and stops with TB6612 STBY low, bounds and
  resynchronizes the UART command parser, and avoids unbounded dynamic serial
  input. Its short lease is checked even during old blocking servo delays.
  N5 camera commands no longer overwrite the motor mode. The ultrasonic wait is
  capped at 12 ms and repeated telemetry uses a 200 ms cache; no echo preserves
  the existing 150 cm reporting convention for compatibility. Proxy viewers
  share one distance poll. A missing echo is **not proof** that the way is clear.
- The MJPEG parser limits header/frame sizes and rejects invalid JPEG markers;
  a slow subscriber retains at most one waiting frame. Upstream read and
  downstream write deadlines prevent indefinite stalls. Closed spectators and
  pilot sockets are cleaned up; the front door closes both forwarding tasks.
- Removed AVR `sprintf` formatting from numeric sensor replies, preserving
  the brace/tag wire format and recovering flash space. The build pins the known
  library versions and size flags.

Timing (software deadlines, not a certified stopping time): browser explicit
renewal 350 ms; proxy owner expiration 1500 ms; ESP32 owner expiration 1600 ms;
UNO remote motion expiration 1800 ms. Actual motor stopping time is not measured.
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

Install [Arduino CLI 1.2.2](https://github.com/arduino/arduino-cli/releases/tag/v1.2.2);
Python 3.12+, Node 22, C/C++ compiler, and Git. From repo root (Linux/macOS or WSL):

```sh
python3 -m venv .venv
. .venv/bin/activate
pip install -r requirements-dev.txt
tools/test_host.sh

tools/setup_firmware.sh uno
tools/build_firmware.sh uno
# Debian/Ubuntu:
sudo apt-get install build-essential simavr libsimavr-dev libsimavrparts1
tools/test_uno_simavr.sh

tools/setup_firmware.sh esp32
CI_DUMMY_SECRETS=1 tools/build_firmware.sh s3
CI_DUMMY_SECRETS=1 tools/build_firmware.sh wrover
```

These commands compile only. For compile-only ESP checks the script creates a
copy with the placeholder `secrets.example.h`; it does not read actual credentials.
For local use configure the ignored `esp32-cam-sta/secrets.h` only after deciding
hardware compatibility; never commit that file. No real credentials or paid
services are needed in GitHub Actions. The action pipeline tests on push/PR:
host/unit tests, UNO compilation and simavr, separate S3 and WROVER compilations.
It has read-only repository permissions and never flashes hardware. GitHub-hosted
runs are subject to the account's normal runner limits.

### Tests and what they actually cover

See [TESTING.md](TESTING.md) for the extended failure-injection suite, actual
AVR heap/stack sampling, known XFAIL cases and reproducible memory baseline.

- `tests/test_tankctl.py`: original command formatter/reply/URL unit tests.
- `tests/test_robustness.py`: eight Python tests, including malformed and split
  MJPEG parts; one actual aiohttp upstream for multiple subscribers; bounded
  queues; recovery of a silent but still-open fresh-frame socket; stopped pilot after expiry; active owner only can keepalive; no
  spectator stop; cleanup through a real loopback LAN proxy; gzip deck equality.
  The upstream camera is a loopback mock, not real silicon.
- `tests/leases.cpp`: portable tests of the exact lease code included by the
  embedded builds, including timer rollover and expiration not restarting motion.
- `tests/deck_state.js`: actual inline browser script tested with a small DOM
  and WebSocket double: no spectator stop, no drive on stale video, pilot
  renewal, blur stop, stale-video stop, and no replay after reconnect. This is not a real browser
  rendering a physical camera feed.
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

Local verification on Arduino AVR core 1.8.6, FastLED 3.6.0, Servo 1.2.2:
UNO 26,214 / 32,256 bytes program storage and 1,051 / 2,048 static SRAM
after removal of the handheld IR receiver and IRremote dependency. The earlier
IR-enabled baseline was 31,236 / 32,256 and 1,305 / 2,048 respectively. With
Arduino ESP32 core 3.2.1: S3 1,051,330 / 3,342,336 program storage and
53,648 / 327,680 static RAM; WROVER 1,087,402 / 2,097,152 program storage
and 53,896 / 327,680 static RAM. Static SRAM use is not runtime memory profiling.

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
