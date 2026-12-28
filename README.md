# Conqueror Tank

**Reliability fork:** see [RELIABILITY.md](RELIABILITY.md) for the changes, paired firmware build instructions, real AVR CPU simulation, and GitHub Actions. This is a hardware-unverified development branch; verify the exact board revision before flashing.

A WiFi control stack for an ELEGOO Conqueror tracked tank: a live camera feed
and a browser cockpit you can drive from a phone, a laptop, or a gamepad, over
your LAN or remotely. Built on top of ELEGOO's stock kit, with a custom ESP32
camera firmware, an optional same-origin single-operator proxy, and a small control CLI.

_Photos coming soon. Drop them in `images/` and link them here._

<!-- TODO: add photos of the tank, the cockpit UI, and the wiring -->

## What this is built on

This project starts from the official ELEGOO Conqueror Robot Tank Kit and keeps
the stock Arduino UNO firmware mostly intact. The original source, manual,
schematics, and app are ELEGOO's:

- Tutorial: https://www.elegoo.com/blogs/arduino-projects/elegoo-conqueror-robot-tank-tutorial
- Official code repo: https://github.com/elegooofficial/ELEGOO-Conqueror-Robot-Tank-Kit
- Full kit archive (2022.03.23): https://archive.org/details/elegoo-conqueror-robot-tank-kit-2022.03.23

The `ConquerorCar_Driver_20220311/` directory here is ELEGOO's UNO firmware
(the 2022.03.11 release) with one command added by us. The rest of the code in
this repo is new.

## Hardware

- ELEGOO Conqueror tracked tank chassis with the TB6612 motor-driver shield
- Arduino UNO R3: runs the stock firmware, drives the two tracks, the pan/tilt
  servos, the ultrasonic rangefinder, the line-tracking sensors, the LEDs, and
  the IMU
- ESP32 camera module: runs our firmware, joins WiFi, streams the camera, and
  bridges commands to the UNO

### A note on the camera board revision

ELEGOO's docs describe an ESP32-WROVER camera. Newer Conqueror units ship an
**ESP32-S3** instead. The two differ in USB (the S3 uses native USB-Serial-JTAG
and enumerates as `/dev/ttyACM*`, the WROVER used a CH340 on `/dev/ttyUSB*`),
flash layout, and camera pin map. If your board is an S3, build the camera
firmware for `esp32:esp32:esp32s3` with an 8 MB OTA partition scheme. The WROVER target has its own verified pin map (the M5STACK_WIDE profile in ELEGOO’s 2021 official archive). See [hardware profiles](RELIABILITY.md#hardware-profiles) and do not infer module flash/PSRAM size just from the chip name.

## How it fits together

```
browser / gamepad  ──WiFi──>  proxy stack (host)  ──WiFi──>  ESP32 camera  ──serial──>  Arduino UNO  ──>  motors, servos, sensors
     the deck                 tank_proxy +                   esp32-cam-sta            stock firmware
                              deck_server                                             + N120/N122
```

- The **UNO** executes numbered commands that reach it as compact
  [binary messages](docs/uart-protocol.md) over serial:
  `N102` (rocker drive), `N5` (servo pan/tilt), `N101` (line/obstacle/follow
  mode), `N21` (rangefinder), plus our `N120`, `N122` and `N123` (below).
- The **ESP32** (`esp32-cam-sta/`) joins your WiFi in station mode, serves the
  cockpit and the camera, and translates JSON commands for the UNO on `Serial2`
  (GPIO3 RX / GPIO40 TX at 9600 baud). It exposes HTTP on port 80, the MJPEG
  stream on 81, a WebSocket on 82, and a raw TCP command port on 100.
- The **deck** (`deck/index.html`) is a single-page cockpit: live video, touch
  controls, keyboard shortcuts, snapshots, and Arcade gamepad support
  (see below). The ESP32 serves an embedded copy of it, or you can
  run it through the proxy stack.
- The **proxy stack** (`tools/`) runs on a host machine for local/HTTPS access.
  One authenticated cockpit session has one video and one command connection;
  the proxy does not fan out to spectators. `deck_server.py` provides the token-gated
  LAN entry. See [exclusive session and reconnection behavior](SESSION.md).
- `tankctl.py` is a command-line driver for scripting and testing.
- `tuner/` is a small web tool for tuning the obstacle-avoidance timing.

## What we changed from the stock kit

### UNO firmware: added the `N120` atomic tank-drive command

The stock per-track drive path fights itself on this chassis. Both motors share
one TB6612 standby (`STBY`) pin, so driving one track at a time with the stock
command leaves the other track stuck at a stale speed instead of independent.
The result: pushing one stick forward made the tank veer or spin instead of
going straight.

`N120` fixes this by setting **both** motors in a single atomic call, so
per-track control never straddles two commands:

```
N120  D1=<A speed 0-255>  D2=<A dir: 0 stop / 1 fwd / 2 back>
      D3=<B speed 0-255>  D4=<B dir: 0 stop / 1 fwd / 2 back>
```

`A` is the right track, `B` is the left track. Both directions set to `1` drive
the tank straight forward. The reliability fork also adds an independent motor lease on the UNO and other changes described in [RELIABILITY.md](RELIABILITY.md). Physical compatibility remains to be verified.

### UNO firmware: manual body intent `N122` (#57)

The experimental cockpit sends two signed dimensionless demands instead of
the paired PWM targets: `N122 D1=<forward/reverse -1000..1000>
D2=<nose-right turn -1000..1000>` and optional explicit straight-assist G=1.
The UNO mixes both motor targets under the existing PWM limits and lease.
The old N120 low-level command is retained; the new cockpit needs the
matching ESP32/UNO firmware. See [manual motion intent](docs/manual-motion-intent.md)
for sign, scale, compatibility and verification.

### UNO firmware: manual camera direction `N123` (#61)

Mouse/arrows and the right stick now request two signed directions (`D1` pan,
`D2` tilt, each −1/0/+1), rather than incremental absolute angles. The UNO
owns its local 45°/s trajectory, acceleration, limits and short camera lease.
N123 neutral brakes to hold independently of N122 drive release; N100 remains
global STOP. Center and sliders retain N5. See [Camera motion](CAMERA_MOTION.md)
for compatibility and verification. Use matching experimental ESP32 and UNO
builds, not an old controller receiving an unknown command.

### ESP32 camera: a new station-mode firmware

ELEGOO's stock camera firmware runs the module as its own access point and pairs
with their app. `esp32-cam-sta/` replaces that: it joins an existing WiFi
network so the tank is reachable on your LAN (and, with something like Tailscale,
remotely). Notable settings:

- Camera defaults to **VGA at JPEG quality 14** (lighter than the stock
  SVGA/12) so the MJPEG stream stays smooth over WiFi. The camera API can adjust resolution and quality within the allocated frame-buffer limits.
- **Auto-recovery watchdogs**: independent capture/send deadlines plus the existing task/network watchdogs. Browser decoding and reconnect are separately monitored; no WebSocket heartbeat can mask an expired video deadline.
- Token-gated API so the tank is not wide open on your network.

**Image orientation (S3):** the firmware reverses the camera driver's freshly
initialized horizontal mirror setting to compensate for the reported mirrored
ELEGOO S3 image (#46). This is a sensor setting, so both MJPEG and JPEG snapshots
get the same correction without changing camera or movement commands. The
existing OV3660 vertical flip and WROVER defaults are unchanged. During an active
authorized cockpit session the existing `/control?var=hmirror&val=0` or
`val=1` camera API can override horizontal orientation; the override lasts
until camera reinitialization. Verify the default on hardware with the robot
stationary and an asymmetric printed target (readable text and a marker on one
side). Compare both the live feed and a new snapshot after any queued startup
frames have cleared, then repeat after restarting. Hardware validation is needed
for different module revisions.

### The cockpit, proxy, and CLI

The browser cockpit supports explicit keyboard/mouse, standard DualShock 4,
and touch profiles. W/S sets direction immediately; holding A/D increases
a virtual steering request within the selected PWM cap, with immediate release.
In fullscreen the operator can deliberately capture the mouse for camera
control. Standard DualShock uses continuous Arcade Drive, the right stick for camera
direction, and Square to center the camera. The video diagnostics and camera target
overlay remain local. See [controls, profiles and tests](COCKPIT.md).

## Setup

For firmware setup, native Windows/PowerShell and GNU Make commands, local artifacts and explicit USB uploads, use the [cross-platform build guide](BUILD.md).

### 1. ESP32 camera firmware

```
cp esp32-cam-sta/secrets.example.h esp32-cam-sta/secrets.h
# edit secrets.h: your WiFi SSID/password, the tank's hotspot name/password,
# and a private ACCESS_TOKEN (e.g. `openssl rand -hex 16`). secrets.h is gitignored.
```

Open `esp32-cam-sta/` in the Arduino IDE (or arduino-cli), select your board
(`esp32:esp32:esp32s3` for an S3 module, 8 MB OTA partition scheme), and flash.
A router is optional: leave both STA fields empty for the first build. Join the
robot hotspot, then open **http://192.168.4.1/wifi/** to select a router without
rebuilding. On your router the connected robot advertises `conqueror.local`.
See [phone setup, status and recovery](WIFI_SETUP.md).

### 2. UNO firmware

Build the paired UNO firmware with `tools/setup_firmware.sh uno` and `tools/build_firmware.sh uno`. The latter selects tested size-optimization flags. See the [safe commissioning guide](RELIABILITY.md#commissioning) before uploading either firmware.

### 3. The proxy stack (optional, for same-origin or remote use)

```
pip install -r requirements.txt
python3 tools/tank_proxy.py     # single-operator proxy, port 8790
python3 tools/deck_server.py    # token-gated LAN door, port 8791
```

Then open the deck from the host. For local development without hardware, run
`python3 tools/mock_tank.py` to stand up a fake tank.

You can also point a browser at `http://conqueror.local/?k=YOUR_TOKEN` on your LAN, or the hotspot URL if directly connected. The ESP32 allows one active cockpit across both access paths. Disconnect it before switching devices; the proxy remains optional for secure-context and remote access.

## Regenerating the embedded deck

The ESP32 serves a gzipped copy of `deck/index.html` from
`esp32-cam-sta/deck_html.h`. After editing the deck, regenerate that header:

```
tools/embed_deck.sh
```

## UNO infrared remote receiver

The handheld infrared remote controller and its IRremote dependency have been
removed from UNO firmware. The original optical line-following sensors and the
physical onboard mode button remain, as do the existing UART, browser, CLI and
rocker command formats. No pin has been repurposed. See [RELIABILITY.md](RELIABILITY.md)
for the measured change in memory and validation limits.

## Roadmap

Planned additions (hardware on the way):

- **Dump bed**: an MG996R servo tilting a cargo bed, dump-truck style, driven by
  a new command and a control in the cockpit.
- **Front rangefinder upgrade**: a single-point ToF lidar (TF-NOVA) to replace
  or augment the stock ultrasonic sensor for obstacle avoidance.
- **360-degree lidar**: an LD19 spinning 2D scanner for real mapping and
  richer obstacle sensing, likely hosted on a dedicated microcontroller and fed
  up to the deck.

## Credits and licensing

The tank kit, its schematics, its app, and the original UNO firmware in
`ConquerorCar_Driver_20220311/` are ELEGOO's work; see the links at the top.
That directory also bundles third-party Arduino libraries (I2Cdev,
MPU6050, PinChangeInt, and, in the full kit, FastLED and IRremote), each under
its own license.

The generated `uart_link_bp` files come from bitproto (BSD-3-Clause, see
`protocol/LICENSE-bitproto.txt`).

Everything else in this repository, the ESP32 `esp32-cam-sta` firmware, the
deck, the `tools/` proxy stack, `tankctl.py`, and the tuner, is released under
the MIT License (see `LICENSE`).

This is a personal hobby project and is not affiliated with or endorsed by
ELEGOO.
