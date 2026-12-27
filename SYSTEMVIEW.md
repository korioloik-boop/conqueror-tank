# Optional ESP32-S3 SystemView diagnostic firmware

This is an opt-in scheduler/interrupt tracing build for the stock ELEGOO
ESP32-S3 WROOM board (8 MB quad flash, 8 MB octal PSRAM). It is **not** the
normal firmware, not for WROVER, and does not change the UNO firmware, command
protocol, camera application source, or ordinary Arduino build/upload targets.
No device is accessed by the build. Do not use this diagnostic variant for normal
robot operation. Always isolate actuator power before using a debugger.

## Why a separate SDK?

The normal Arduino-ESP32 3.2.1 board package selects the `qio_opi` variant of
`esp32-arduino-libs-idf-release_v5.4-858a988d-v1.zip`. Its `versions.txt`
identifies ESP-IDF commit `858a988d6e` and its S3 `qio_opi/include/sdkconfig.h`
has `CONFIG_APPTRACE_DEST_NONE=1` (no AppTrace or SystemView transport). Although
FreeRTOS trace facility is enabled, the prebuilt archive lacks SystemView hooks.
Editing that header or adding compiler defines to the Arduino CLI command would
not rebuild FreeRTOS. See [Arduino FAQ](https://docs.espressif.com/projects/arduino-esp32/en/latest/faq.html)
and [Arduino as an IDF component](https://docs.espressif.com/projects/arduino-esp32/en/latest/esp-idf_component.html).

Instead the build stages the existing sketch and compiles it, Arduino and all
required IDF libraries together. The dependencies are:

| Item | Pin |
|---|---|
| ESP-IDF | [858a988d6eb90f54661abe282c523879c6ad0116](https://github.com/espressif/esp-idf/commit/858a988d6eb90f54661abe282c523879c6ad0116), 5.4.2 release branch, from the regular SDK's release archive |
| Arduino as component | [3.2.1](https://components.espressif.com/components/espressif/arduino-esp32/versions/3.2.1) |
| Camera component | [2.0.15](https://components.espressif.com/components/espressif/esp32-camera/versions/2.0.15) |
| mDNS | 1.8.2, same version as the regular SDK |
| IDF Component Manager | 2.5.3 (lock file format 2.0.0) |
| Transitive components | [`dependencies.lock`](diagnostics/systemview/dependencies.lock), versions and component hashes |
| Xtensa compiler | `esp-14.2.0_20241119` (GCC 14.2.0), installed by the pinned IDF |
| Espressif OpenOCD | `v0.12.0-esp32-20250422`, installed by the pinned IDF |

The SDK archive is available from the [official library builder release](https://github.com/espressif/esp32-arduino-lib-builder/releases/tag/idf-release_v5.4).
The camera version is pinned separately because the regular SDK's `versions.txt`
does not identify its camera source revision. Diagnostic component selection and
some Kconfig defaults can differ from Arduino's prebuilt SDK, so even without
recording a trace the diagnostic firmware is not a byte-for-byte production
baseline. In particular, do not interpret an absolute FPS difference as purely
tracing overhead. Keep tests on the same board, source commit, resolution and
network conditions; compare diagnostic recording off/on as well as the normal
build. No timing or physical reliability result follows from compiling it.

## 1. Install the separate SDK once

You need Git, Python 3.11+ (3.12 recommended), the ESP-IDF prerequisites (CMake,
Ninja, and platform-specific packages) and several GB of space. The regular
Arduino CLI installation is not touched. On Windows choose a short ASCII path
without spaces, including for ESP-IDF and its tools, Python and temporary build
folder. See [Windows prerequisites](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32s3/get-started/windows-setup.html).
The ESP-IDF Tools Installer can install the prerequisites and WinUSB driver.
Use a separate Git checkout of the exact IDF revision below, not an arbitrary
5.4.x installer-selected checkout. Replace the illustrative paths as appropriate.

**Windows PowerShell** (run once from a shell with Git/Python prerequisites):

```powershell
$SDK = 'C:\esp\conqueror-idf'
git init $SDK
git -C $SDK remote add origin https://github.com/espressif/esp-idf.git
git -C $SDK fetch --depth 1 origin 858a988d6eb90f54661abe282c523879c6ad0116
git -C $SDK checkout --detach FETCH_HEAD
git -C $SDK submodule update --init --recursive --depth 1 --jobs 8
Push-Location $SDK
.\install.ps1 esp32s3
. .\export.ps1
Pop-Location
python -m pip install "idf-component-manager==2.5.3"
```

If `export.ps1` cannot run under the machine's PowerShell policy, use the
Espressif ESP-IDF Command Prompt and the checkout's `install.bat` / `export.bat`
instead; do not make a system-wide execution-policy change. On later sessions,
activate this checkout (`. C:\esp\conqueror-idf\export.ps1`) before building.

**Linux / macOS**: install the [platform prerequisites](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32s3/get-started/linux-macos-setup.html),
then:

```sh
SDK="$HOME/esp/conqueror-idf"
git init "$SDK"
git -C "$SDK" remote add origin https://github.com/espressif/esp-idf.git
git -C "$SDK" fetch --depth 1 origin 858a988d6eb90f54661abe282c523879c6ad0116
git -C "$SDK" checkout --detach FETCH_HEAD
git -C "$SDK" submodule update --init --recursive --depth 1 --jobs 8
(cd "$SDK" && ./install.sh esp32s3)
. "$SDK/export.sh"
python -m pip install "idf-component-manager==2.5.3"
```

The SDK's `IDF_PATH` and `IDF_PYTHON_ENV_PATH` must be set by its export script.
The build verifies the IDF Git revision and component manager version, rejects
tracked SDK modifications and refuses a changed dependency lock.
First compilation downloads the locked registry components and recompiles the
kernel; it can take considerably longer than an Arduino sketch build. Keep the
IDF download cache when retrying. It is not necessary to install an Arduino
IDE, PlatformIO or another framework.

## 2. Build only (no USB connection required)

From the repository root in the activated shell:

```powershell
py -3 tools/firmware.py systemview --dummy
# or, with native GNU Make installed:
make systemview DUMMY=1
```

On Linux/macOS, substitute `python3` for `py -3`. Optional `--out` / `OUT` works
as for the normal build. No `TARGET` is necessary; `TARGET=s3` is accepted,
other boards and port arguments are rejected. The script runs only `idf.py
build`, never `flash`, `monitor`, JTAG or a device enumeration. The `--dummy`
mode does not read or overwrite the user's ignored `secrets.h`; it generates a
fresh private test credential, then deletes the entire staged project when
finished. Detailed failure output is available in dummy mode with generated
credentials redacted; real-credential compile output is not printed. CI may only
use dummy settings. The existing automatic Windows CI stays unchanged.

The new output directory is:

```
build/conqueror-fw/systemview-s3/<source-commit>-<local|compile-only>-<UTC>-<unique>/
```

Every successful build contains `conqueror-systemview.elf`, the link map,
application and other image files, resolved `sdkconfig`, `dependencies.lock`
and a SHA-256 manifest. The build **fails** unless the resolved configuration
actually enables JTAG AppTrace and SystemView on the dual-core S3, the rebuilt
FreeRTOS archive references the trace hooks, and the final linked ELF defines
those hooks, the SystemView initializer and AppTrace initialization routine.
This verifies instrumentation compiled into the executable, not physical trace
capture. The build discards the temporary project and does not create an upload
pointer for the normal S3 target. `make clean` still removes the local
`conqueror-fw` history; copy desired traces elsewhere before cleaning.

### A local image for the stationary diagnostic bench

Only the owner can decide when to load this image. First keep a known-good
normal S3 build and a private factory/flash backup. Use the existing ignored
`esp32-cam-sta/secrets.h` (see [BUILD.md](BUILD.md)); do not change the example or
commit a real header. Then run `py -3 tools/firmware.py systemview` (or `make
systemview` with `DUMMY` unset). The local artifact set additionally contains
IDF's `flash_args`/`flasher_args.json`. Dummy builds omit those deployment
arguments; do not deploy them. The diagnostic compiler's ELF, BIN, map and
captured trace can all contain private data. Keep them local; never upload them
as GitHub artifacts or issues.

The normal `upload s3` selects **only the ordinary Arduino artifact**, not this
image. On an actuator-disabled stationary bench, after independently verifying
the camera board, its USB port and the manifest, a local diagnostic image can
be loaded manually with the IDF environment's esptool (4.x). From the exact
successful *local* artifact directory, review `flash_args` and match its
relative bootloader/partition/app images. Example using the **placeholder**
`COM5` (verify the port rather than assuming it):

```powershell
python -m esptool --chip esp32s3 --port COM5 write_flash '@flash_args'
```

Do not flash the diagnostic app BIN at offset zero or mix its files with
another build. Partition layout matches `default_8MB.csv`; the flash arguments reinitialize
OTA selection, but NVS is not a build image. Do not erase all flash, change security fuses, or replace the bootloader
with an unrelated file. This is a separate, explicit owner operation, not a
Make target or part of CI.

## 3. Capture a short dual-core trace over built-in USB-JTAG (Windows)

Only after the diagnostic image is deliberately installed by the owner, with
robot actuators physically unpowered and the frame stationary, connect the
camera's own native USB data port. A native USB-Serial/JTAG device was observed
on this board, but the existing COM port alone does not establish that the
separate JTAG interface is accessible on Windows. Do not change any wiring or
eFuses merely to make tracing work. Follow [Espressif's S3 built-in JTAG
setup](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32s3/api-guides/jtag-debugging/configure-builtin-jtag.html)
if necessary: `LIBUSB_ERROR_NOT_FOUND` typically calls for the Espressif
**WinUSB support for JTAG (ESP32-C3/S3)** driver from the ESP-IDF Tools Installer
2.8 or newer. Preserve the USB serial interface. Close other serial/debug
sessions, and use the Espressif OpenOCD in the activated pinned SDK, not a generic
OpenOCD distribution. Do not leave a debug/Telnet server exposed to the LAN.

In a PowerShell terminal, choose a local writable directory for traces and run:

```powershell
# Start in the desired local trace output directory.
openocd --version
openocd -s "$env:OPENOCD_SCRIPTS" -c 'bindto 127.0.0.1' -f board/esp32s3-builtin.cfg
```

In a second terminal connect a Telnet client to `127.0.0.1:4444` (Windows Telnet
Client is optional and may need enabling). At the OpenOCD prompt, while the
camera-only firmware is running:

```text
esp sysview start file://pro-cpu.SVDat file://app-cpu.SVDat 1 5242880 10
esp sysview status
esp sysview stop
```

The command writes two files into OpenOCD's working directory; the arguments
request a 1 ms polling interval, maximum received size of 5 MiB and idle
timeout of 10 seconds, as described in the [IDF Application Trace guide](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32s3/api-guides/app_trace.html#openocd-systemview-tracing-command-options).
Stop manually after a short observation; an idle timeout is not a guaranteed
wall-clock recording limit. Close OpenOCD when finished. Do not issue debugger
halts or resets while actuators are powered.

For **offline viewing**, install [SEGGER SystemView](https://www.segger.com/products/development-tools/systemview/).
Back up its `Description/SYSVIEW_FreeRTOS.txt` and use the event mapping from the
exact SDK's `tools/esp_app_trace/SYSVIEW_FreeRTOS.txt` (the ESP-IDF event IDs differ
from stock FreeRTOS). Open each SVDat in its own SystemView instance as described
by the IDF 5.4.2 [dual-core visualization guide](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32s3/api-guides/app_trace.html#data-visualization).
The collected trace is not a serial terminal log and no SEGGER/J-Link hardware
probe is required for this native USB JTAG capture. The two files are not one
merged timeline. Keep the ELF, map, manifest and exact trace pair together.
Restore the original FreeRTOS mapping if later analyzing an unrelated target.

## 4. Interpretation and rollback

The tracing config enables FreeRTOS scheduler transitions, ready states, ISR and
idle events, both cores, and an ESP timer timestamp source. JTAG tracing leaves
the existing UNO UART unchanged. No extra application task or message protocol
has been added. Trace traffic, instrumentation and debug attachment may affect
memory, scheduling, and watchdog behavior; buffer overflow and missing events
are possible even with finite waits. Do not disable watchdogs in normal firmware
or infer elapsed times across a halt. A successful build alone does not prove
that native USB JTAG capture works on this specific board, the camera streams,
or frame-rate fluctuations are resolved.

When finished, disconnect OpenOCD, restore the normal S3 firmware using the
[standard build/upload workflow](BUILD.md), and check camera-only baseline
behavior before reconnecting actuator power. Use a matched ordinary bootloader,
partition table and application (not just one replacement binary), and preserve
NVS or restore from a verified private backup if necessary. UNO firmware and Wi-Fi
settings should not be changed for the trace experiment.

References: [ESP-IDF v5.4.2 SystemView example](https://github.com/espressif/esp-idf/tree/858a988d6eb90f54661abe282c523879c6ad0116/examples/system/sysview_tracing),
[Arduino 3.2.1 component manifest](https://github.com/espressif/arduino-esp32/blob/3.2.1/idf_component.yml),
[Arduino static library builder](https://docs.espressif.com/projects/arduino-esp32/en/latest/lib_builder.html).
