# Conqueror Tank

A WiFi control stack for an ELEGOO Conqueror tracked tank: a live camera feed
and a browser cockpit you can drive from a phone, a laptop, or a gamepad, over
your LAN or remotely. Built on top of ELEGOO's stock kit, with a custom ESP32
camera firmware, a multiplexing video proxy so several people can watch and
drive at once, and a small control CLI.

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
firmware for `esp32:esp32:esp32s3` with an 8 MB OTA partition scheme. If you
have the WROVER, target that instead. Everything above the firmware (the deck,
the CLI, the serial protocol) is identical either way.

## How it fits together

```
browser / gamepad  ──WiFi──>  proxy stack (host)  ──WiFi──>  ESP32 camera  ──serial──>  Arduino UNO  ──>  motors, servos, sensors
     the deck                 tank_proxy +                   esp32-cam-sta            stock firmware
                              deck_server                                             + N120
```

- The **UNO** speaks a small JSON protocol over serial: numbered commands like
  `N102` (rocker drive), `N5` (servo pan/tilt), `N101` (line/obstacle/follow
  mode), `N21` (rangefinder), plus our `N120` (below).
- The **ESP32** (`esp32-cam-sta/`) joins your WiFi in station mode, serves the
  cockpit and the camera, and forwards commands to the UNO over `Serial2`
  (GPIO3 RX / GPIO40 TX at 9600 baud). It exposes HTTP on port 80, the MJPEG
  stream on 81, a WebSocket on 82, and a raw TCP command port on 100.
- The **deck** (`deck/index.html`) is a single-page cockpit: live video, touch
  controls, keyboard shortcuts, snapshots, and full gamepad support with two
  drive modes (see below). The ESP32 serves an embedded copy of it, or you can
  run it through the proxy stack.
- The **proxy stack** (`tools/`) runs on a host machine. The ESP32 can only
  hold a couple of stream sockets, so `tank_proxy.py` pulls **one** camera
  stream and **one** WebSocket from the tank and fans them out to any number of
  browsers. `deck_server.py` sits in front of it as a token-gated LAN door.
  This is what lets two people drive from two devices at the same time.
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
the tank straight forward. This is the only change to ELEGOO's firmware;
everything else (line tracking, obstacle avoidance, follow, the app protocol) is
untouched and still works.

### ESP32 camera: a new station-mode firmware

ELEGOO's stock camera firmware runs the module as its own access point and pairs
with their app. `esp32-cam-sta/` replaces that: it joins an existing WiFi
network so the tank is reachable on your LAN (and, with something like Tailscale,
remotely). Notable settings:

- Camera defaults to **VGA at JPEG quality 14** (lighter than the stock
  SVGA/12) so the MJPEG stream stays smooth over WiFi. The deck can raise the
  resolution and quality live.
- **Auto-recovery watchdogs**: a task watchdog reboots on a hard loop freeze
  (15 s), and a network deadman reboots if a wedged WiFi stack stops passing
  traffic (20 s). The camera used to occasionally lock up; these bring it back
  on its own.
- Token-gated API so the tank is not wide open on your network.

### The cockpit, proxy, and CLI

The deck, the multiplexing proxy, `deck_server.py`, `tankctl.py`, and the tuner
are all new. Gamepad drive has two modes:

- **Simplified**: left stick is 8-way drive, right stick pans and tilts the
  camera.
- **Manual**: both sticks are independent tank tracks (left stick = left track,
  right stick = right track), camera on the D-pad and shoulder buttons.

Triangle toggles the mode; keyboard shortcuts mirror the modes and the snapshot
button.

## Setup

### 1. ESP32 camera firmware

```
cp esp32-cam-sta/secrets.example.h esp32-cam-sta/secrets.h
# edit secrets.h: your WiFi SSID/password, the tank's hotspot name/password,
# and an ACCESS_TOKEN (e.g. `openssl rand -hex 16`). secrets.h is gitignored.
```

Open `esp32-cam-sta/` in the Arduino IDE (or arduino-cli), select your board
(`esp32:esp32:esp32s3` for an S3 module, 8 MB OTA partition scheme), and flash.
The tank comes up on your WiFi as `conqueror.local`.

### 2. UNO firmware

Open `ConquerorCar_Driver_20220311/` in the Arduino IDE and flash it to the UNO
R3. If the Arduino IDE cannot find the bundled libraries (FastLED, IRremote),
install them from the Library Manager or from ELEGOO's kit archive linked above.

### 3. The proxy stack (optional, for multi-viewer or remote use)

```
pip install aiohttp
python3 tools/tank_proxy.py     # multiplexing proxy, port 8790
python3 tools/deck_server.py    # token-gated LAN door, port 8791
```

Then open the deck from the host. For local development without hardware, run
`python3 tools/mock_tank.py` to stand up a fake tank.

You can also just point a browser straight at `http://conqueror.local/` and let
the ESP32 serve the cockpit itself; the proxy stack is only needed when more
than one or two clients watch the stream at once.

## Regenerating the embedded deck

The ESP32 serves a gzipped copy of `deck/index.html` from
`esp32-cam-sta/deck_html.h`. After editing the deck, regenerate that header:

```
tools/embed_deck.sh
```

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
That directory also bundles third-party Arduino libraries (ArduinoJson, I2Cdev,
MPU6050, PinChangeInt, and, in the full kit, FastLED and IRremote), each under
its own license.

Everything else in this repository, the ESP32 `esp32-cam-sta` firmware, the
deck, the `tools/` proxy stack, `tankctl.py`, and the tuner, is released under
the MIT License (see `LICENSE`).

This is a personal hobby project and is not affiliated with or endorsed by
ELEGOO.
