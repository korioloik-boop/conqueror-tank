# Build and upload the paired firmware

Use **Arduino CLI** from the repository root. All board profiles and version pins are in
[`tools/firmware.json`](tools/firmware.json); the PowerShell, GNU Make and CI commands
below invoke the **same Python entry point**. No WSL, Bash, IDE, or connected board
is needed to compile on Windows. The targets are:

| Target | Hardware |
|---|---|
| `uno` | ATmega328P UNO R3 with **TB6612** motor shield; not DRV8835 |
| `s3` | ELEGOO ESP32-S3 camera, 8 MB quad flash, 8 MB octal PSRAM |
| `wrover` | Original ELEGOO WROVER camera, 4 MB flash, PSRAM enabled |

The scripts don't guess the board from its USB name. Match the physical module,
flash, PSRAM and shield to the profile. See [hardware profiles](RELIABILITY.md#hardware-profiles).

## First build

Install Python 3.11+ (3.12 recommended) and the [pinned Arduino CLI release](https://github.com/arduino/arduino-cli/releases/tag/v1.2.2);
put `arduino-cli` on PATH (or set `ARDUINO_CLI` to an executable path).
GNU Make is optional: on Windows use native GNU Make, not MSVC `nmake`.
Download or clone this repository. Open a terminal in its root.

**Windows PowerShell** (no Make required):

```powershell
py -3 tools/firmware.py setup uno
py -3 tools/firmware.py setup s3
py -3 tools/firmware.py build uno
py -3 tools/firmware.py build s3 --dummy
```

**Linux and macOS**, or Windows with GNU Make:

```sh
make setup TARGET=uno
make setup TARGET=s3
make build TARGET=uno
make build TARGET=s3 DUMMY=1
```

Use `python3 tools/firmware.py ...` on Linux/macOS without Make. Make defaults to
`python3` on Unix or `py -3` on Windows; override with `PYTHON=python` if needed.
S3 and WROVER share a core installation but need separate builds.
Setup installs pinned cores/libraries into the Arduino CLI environment. UNO
requires FastLED and Servo, not IRremote. Existing IRremote installations in a
shared Arduino sketchbook are left alone and are not linked by this firmware. To isolate
this from existing sketches, use Arduino CLI's `ARDUINO_DIRECTORIES_DATA` and
`ARDUINO_DIRECTORIES_USER` directories consistently for setup, build and upload.

## Optional diagnostic S3 build

For the separately rebuilt ESP-IDF/SystemView trace image, see [SYSTEMVIEW.md](SYSTEMVIEW.md).
Use `make systemview DUMMY=1` (or `py -3 tools/firmware.py systemview --dummy`)
only after activating its pinned SDK. This is not a normal upload target and
does not alter the regular Arduino installation or CI.

## Build a local ESP image

A dummy ESP build uses an isolated copy with disposable random test settings and **cannot be uploaded**
through this workflow. For a real local build, create the ignored `esp32-cam-sta/secrets.h`
from the example only if it does not exist. Set a private hotspot password (8–63
bytes) and a separate random access token (16–63 bytes). Leave both station
fields empty for AP-only boot; add or change a router later in [Wi-Fi setup](WIFI_SETUP.md). Do not send, commit or
publish that header, build logs containing private diagnostics, or **any resulting ESP binaries**.

```powershell
if (!(Test-Path esp32-cam-sta/secrets.h)) {
    Copy-Item esp32-cam-sta/secrets.example.h esp32-cam-sta/secrets.h
}
notepad esp32-cam-sta/secrets.h
py -3 tools/firmware.py build s3
```

On Linux/macOS use `cp -n esp32-cam-sta/secrets.example.h esp32-cam-sta/secrets.h`,
edit locally, then `make build TARGET=s3`. Only the bootstrap defaults or access token require a rebuild.
`setup` and `build` never overwrite the real header or flash hardware.

## Explicit upload only

Preserve a factory backup before first flashing. Close Serial Monitor and other
serial clients. Use a USB **data** cable, connect only the board you intend to
flash, and compare the port list with that board unplugged vs plugged in.

1. With robot power off, put the UNO shield's **UPLOAD/CAM** switch on **UPLOAD**.
   Plug the UNO USB port into the PC. Upload the UNO build to the **UNO's** port.
2. Disconnect USB, then return the switch to **CAM** for normal operation.
3. For the camera, connect its **own** USB port, re-check the port, and upload the
   corresponding S3 or WROVER build. Always upload **both** boards from the same
   version: with mismatched boards only STOP works, see
   [mismatched boards](docs/uart-protocol.md#mismatched-boards).
4. For first commissioning put the robot on a stand with its tracks unloaded;
   see [commissioning](RELIABILITY.md#commissioning).

Examples below use **placeholder ports**. Replace each with the actual board's port.
Only run the command for the board currently connected:

```powershell
py -3 tools/firmware.py ports
py -3 tools/firmware.py upload uno --port COM6
# Later, with the ESP connected and a real local S3 build:
py -3 tools/firmware.py upload s3 --port COM5
```

Make equivalents are `make ports` and e.g. `make upload TARGET=s3 PORT=/dev/ttyACM0`
(Linux), `PORT=/dev/cu.usbmodem1234` (macOS), or `PORT=COM5` (Windows). Upload
selects the latest **successful** build in the chosen output root and checks its board
profile, file digests, pinned tools and listed serial port. A port check cannot
identify a motor shield or distinguish all boards sharing the same USB bridge.

## Output, updating and clean

A successful build prints its artifact directory:
`build/conqueror-fw/<target>/<source-commit>-<local|compile-only>-<UTC>-<unique>/`.
It contains the UNO HEX/ELF or ESP app, bootloader and partition-table BIN files.
The CLI supplies any additional platform flash resources during upload; the app
BIN alone is **not** a complete image for offset zero. The manifest records board
profile, CLI/core/library versions, flags, source revision (if available) and
SHA-256 hashes. Artifacts are local only; CI never publishes or uploads firmware.
A timed-out/failed compilation cannot silently select an old build.

Use `--out "D:/Robot Builds"` or `make build TARGET=uno "OUT=D:/Robot Builds"`
for a custom output parent. Use the same path for upload/clean. `make clean` (or
`py -3 tools/firmware.py clean`) removes only this checkout's marked `conqueror-fw`
subdirectory, including its **entire local build history**; it never clears
Arduino SDK downloads or deletes sources/secrets. To update a clean Git clone,
run `git pull --ff-only`, repeat setup if pins changed, then rebuild both images.
Don't turn a compile-only CI artifact into a deployment image. An ESP image fit
for general distribution needs runtime provisioning ([#14](https://github.com/korioloik-boop/conqueror-tank/issues/14)).

## Tests and troubleshooting

- `make help`: list commands; `make test` runs the host pytest, browser-state and
  C++ lease tests without a device. In a Python virtual environment install
  `python -m pip install -r requirements-dev.txt`; install Node.js 24 and a C++11
  compiler (`c++` or set `CXX` to the g++/clang++ executable). Prefer
  `make test PYTHON=python` inside the venv. Without Make run `python tools/firmware.py test`.
- On Debian/Ubuntu install `build-essential simavr libsimavr-dev libsimavrparts1`,
  build UNO, then run `tools/test_uno_simavr.sh`. Automatic pull-request and
  main-branch CI uses **Windows only**: host regressions plus real UNO, S3 and
  WROVER builds. Open **Actions → Firmware and regression tests → Run workflow**
  and select a ref and `full` for Windows, Linux and macOS 26 (including Linux
  simavr and the Chromium tests), `uno-linux` for just the Linux UNO build and
  simavr, or `browser-linux` for just the Chromium tests. CI never flashes a
  board. [What the video tests cover](docs/video-test-coverage.md).
  Feature-branch pushes do not duplicate open PR checks.
- Core install timed out? Retry `setup` without clearing downloads. The wrapper
  sets a 15-minute timeout if none is configured. Override in PowerShell with
  `$env:ARDUINO_NETWORK_CONNECTION_TIMEOUT='30m'` or on Unix with
  `export ARDUINO_NETWORK_CONNECTION_TIMEOUT=30m`.
- Missing port? Use ports before/after connecting; check the cable/driver,
  permissions (Linux), competing terminal or serial monitor. UNO
  `stk500_getsync(): not in sync`? Recheck the UNO port and **UPLOAD/CAM** switch.
- `--dummy` builds are intentionally rejected by upload. Create local
  settings, rebuild **without** `--dummy` / `DUMMY=1`, then retry.
