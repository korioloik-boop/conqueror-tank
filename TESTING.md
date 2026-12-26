# Failure injection and memory regression suite

## Run locally or in CI (no flashing)

GitHub Actions runs the host suite, real AVR firmware build and simulation, and
both ESP32 firmware builds independently. On Debian/Ubuntu, install the host
packages and use Arduino CLI 1.2.2, Python 3.12 and Node 24 (the CI pins these
versions). `setup_firmware.sh` pins Arduino core and library versions.

```sh
sudo apt-get update
sudo apt-get install -y build-essential simavr libsimavr-dev libsimavrparts1 libcjson-dev
python3 -m pip install -r requirements-dev.txt
tools/test_host.sh
tools/test_esp_serial_mux.sh
tools/setup_firmware.sh uno
tools/build_firmware.sh uno
tools/test_uno_simavr.sh
tools/test_uno_regression.sh
# Only compilation; no upload, no credentials required.
tools/setup_firmware.sh esp32
CI_DUMMY_SECRETS=1 tools/build_firmware.sh s3
CI_DUMMY_SECRETS=1 tools/build_firmware.sh wrover
```

The UNO integration test runs the **actual production ATmega328P ELF in
simavr**, not a reimplementation of the sketch. Pass an alternate ELF as the
first argument for A/B measurement. By default run two independent stress
processes, each with a warmup batch and four identical seeded 160-command
batches; set `STRESS_REPEATS`, `STRESS_BATCH`, `STRESS_ROUNDS` to extend locally.
Each run writes readable logs under ignored `build/tests/`. A short development
run e.g. `STRESS_REPEATS=1 STRESS_BATCH=40 STRESS_ROUNDS=2` is not equivalent to
full CI. The regression script imposes process timeouts and fails on unexpected
assertions/crashes/timeouts. Set `SIMAVR_INCLUDE`, `SIMAVR_LIB`, `CJSON_INCLUDE`
and `CJSON_LIB` for nonstandard native dependency paths.

The ESP bridge harness builds actual `esp32-cam-sta/serial_mux.cpp` against
host Arduino/WiFi/FreeRTOS doubles and real host cJSON. It is **not** ESP32 CPU
emulation. AddressSanitizer, UndefinedBehaviorSanitizer and LeakSanitizer are
enabled by default. Some restricted/ptrace runners cannot run LeakSanitizer:
`ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 tools/test_esp_serial_mux.sh` can
still run ASan/UBSan and the explicit cJSON allocation accounting, but is not a
full LeakSanitizer check. `SANITIZE=0` is for diagnosis only. No fake platform
object is shipped in firmware.

Static ELF report (uses the exact AVR compiler binaries from the pinned core):

```sh
# Substitute the actual arduino-cli data directory on your computer.
python3 tools/profile_uno_elf.py build/uno/ConquerorCar_Driver_20220311.ino.elf \
  --avr-bin "$HOME/.arduino15/packages/arduino/tools/avr-gcc/7.3.0-atmel3.6.1-arduino7/bin"
```

Symbol and DWARF source attribution is useful but approximate under LTO; the
A/B firmware size difference is stronger evidence of actual savings.

## Tests included

- Actual UNO UART contract: safe boot (missing MPU), N100 stop, N120 drive,
  lease expiry/renewal, N1/N3/N4 legacy replies, N5 servo, N7/N8 LED,
  N21 distance, N22 line sensors, N23 ground sensing, N105 brightness, N110
  program mode and N102 rocker stop. Virtual PWM/STBY/direction register
  observations are not measurements of physical tracks or motor driver.
- UNO parser error recovery: truncated/fragmented, concatenated frames,
  embedded NUL, malformed/out-of-range fields, 95/96/150 byte limits, idle and
  active malformed motion, and 120 reproducibly generated malformed frames
  with a valid sentinel after each. Known raw UART parser limitations below
  are explicit expected failures; no JSON parser/pool changes here.
- Virtual ultrasonic echo: absent, stuck high, near, far and cache behaviour;
  STOP arrives during a blocking legacy servo call; eventual stop is checked,
  but no real-time hardware latency bound is asserted.
- UNO heap stress: long/short tags, sensor requests, LED, servo, STOP/drive,
  malformed JSON/heartbeats; identical batch after warming maximum legal tag.
  The actual libc allocator can be constrained by changing the simulated
  `__malloc_heap_end` to inject an allocation failure, then restored. STOP and
  full response after recovery are tested independently from the expected
  loss of the long tag under the forced allocation failure.
- A separate isolated process tests nested arrays in a short valid JSON
  message. Two levels must always complete; the sweep to 20 levels documents
  a known CPU failure at a deeper nesting. The diagnostic only accepts
  simavr's `cpu_Crashed` failure beyond the safe prefix; arbitrary failures
  and timeouts are errors. A future complete pass is reported as XPASS.
- ESP bridge: validation, ownership, expiry, UART buffer saturation, partial
  writes, locked mutex, STOP retry, TCP split/truncated/reconnected sessions,
  UART reply reassembly, successive forced cJSON allocation failures and
  10,000 seeded mixed parse/transport operations. Each parser invocation
  must free every tracked allocation, even on failure. The system host
  cJSON version and 64-bit allocator sizes differ from the ESP-IDF build.
- Python proxy/CLI: actual loopback aiohttp sessions, abrupt upstream drop,
  no replay on reconnect, repeated viewer/upstream cleanup, slow websocket
  write failure, weak-reference queue reclamation, malformed/split/oversize
  MJPEG and partial EOF, UTF-8 length, malformed JSON, command reply timeout
  and cancellation cleanup. C++ lease wraparound stress and browser doubles
  remain included in `tools/test_host.sh`.

## How to interpret memory checks

Static SRAM `.data + .bss + .noinit` is not a leak. AVR allocator heap extent
is `__brkval - __heap_start`. At settled checkpoints walk the actual `__flp`
free list: `occupied = extent - free_storage` includes live allocations and
their headers (not just requested bytes). This is distinct from the heap
high-water mark. Track hole count, total free storage and largest free payload
at quiescent observations; validate address ordering, bounds and acyclicity.
A retained global `String` capacity after warming the longest legal tag is
expected; growing occupied bytes over identical rounds is a regression. The
stress test compares occupied bytes and extent to its warmup baseline.

Sample the actual SP/heap boundary every 64 simulated CPU cycles (excluding
shared GCC prologue/epilogue transitional SP writes) and report deepest sampled
stack, highest extent and smallest sampled *simultaneous* free gap. Independent
peak values may occur at different times; do not subtract both maxima from
free memory as if simultaneous. This is a sampled observation, not a proof of
maximum stack usage or worst-case absence of heap collision. Free-list samples
are taken outside malloc/free; transient holes between samples may be missed.

## Baseline (before IR removal)

Local actual ELF compiled with Arduino CLI 1.2.2, AVR core 1.8.6, FastLED 3.6.0,
Servo 1.2.2 and IRremote 2.8.0, simavr 1.6. Original code base
`97712521470c6c171c152d365291e08912f95ba1`:

| Observation | Baseline |
|---|---:|
| Flash / usable Flash | 31,236 / 32,256 bytes |
| Static SRAM / SRAM | 1,305 / 2,048 bytes |
| Ordinary AVR contract | 319 frames, 369 checks, 3 documented XFAIL |
| Ordinary contract sampled minimum gap | 147 bytes |
| Mixed stress (one full process) | 1,021 UART frames, 259 virtual seconds |
| Stress occupied at warmup/end | 76 / 76 bytes |
| Stress extent at warmup/end | 76 / 76 bytes |
| Stress largest observed heap extent | 130 bytes |
| Stress deepest observed stack | 520 bytes |
| Stress sampled minimum gap | 147 bytes |
| Stress free-list holes at warmup/end of each round | 0 |
| Deliberate heap allocation failure | tag reply XFAIL; STOP and recovery PASS |
| Nested arrays | depth 1–2 PASS; depth 3 CPU crash in simavr |

The stress results establish no observable increasing retained heap in those
finite seeded workloads, not a proof of leak freedom, arbitrary valid JSON or
all malformed input. Host cJSON: 60,904 tracked allocation/frees, zero live
bytes, peak 473 host bytes in the exercised workload. Python suite: 44 passed,
1 xfailed and aiohttp AppKey advisory warnings. A host allocation amount must
not be interpreted as AVR or ESP firmware SRAM usage.

## Stage 1: remove the unused physical IR receiver only

Removed the handheld IR remote receiver, its decoder, polling and application
button handling, and the pinned IRremote installation. No existing UNO pin
was repurposed. Optical line sensors (including N22), onboard key handling,
UART/rocker commands, LED and servo support remain. The bundled ArduinoJson
header and `ApplicationFunctionSet_SerialPortDataAnalysis()` through the end
of its source file were compared byte-for-byte to the test-only baseline;
no JSON, pool, frame format, Wire or unrelated optimization is included.

Actual UNO compile with the same pinned toolchain and flags, in a library
folder containing only FastLED 3.6.0 and Servo 1.2.2 (no IRremote):

| Measure | IR on (baseline) | IR off | Difference |
|---|---:|---:|---:|
| Program storage | 31,236 | 26,214 | -5,022 bytes |
| Static SRAM | 1,305 | 1,051 | -254 bytes |
| Flash free | 1,020 | 6,042 | +5,022 bytes |
| SRAM remaining for stack + heap | 743 | 997 | +254 bytes |

**Verified locally after removal:** real UNO build without IRremote; all seven
original simavr smoke checks (the production ELF); eight original CLI protocol
tests; six browser state checks. No physical hardware was flashed. The extended
IR-off negative, deep-JSON, allocator and repeated stress processes were stopped
before completion, so there is no verified after-removal runtime heap/stack
comparison or full failure-regression pass yet. The code and CI entrypoints
remain available for coordinated follow-up. The baseline seed measurements
above are from completed runs; the final added per-command free-list sampling
stress rerun and second independent full run were also stopped, so do not claim
all final baseline CI steps completed locally. ASan/UBSan and cJSON hook checks
passed locally with LSan disabled due to the restricted runner; CI enables LSan.
Do not treat the additional 254 static SRAM bytes as proof of leak freedom or
of resolving the nested JSON risk. JSON changes are deferred.

### Known failures (do not interpret XFAIL as support for these inputs)

1. Direct UNO UART accepts partial N120 fields, numeric-string N and inner
   command after an outer object (framing resynchronizes at inner `{`). The
   normal ESP bridge rejects the first two, but raw UART is not a trusted
   validator. The nested object test illustrates the additional framing gap.
2. Duplicate JSON keys can be accepted by the Python parser and ESP bridge;
   they may select different values. Marked explicitly in both suites.
3. A constrained UNO allocator can lose the expected response tag rather than
   return a clean allocation failure. Correct STOP and subsequent recovery
   are separate checks.
4. Three nested arrays (small frame, extra ignored field) caused the real
   baseline firmware to stop in simavr `cpu_Crashed`; the `__brkval` diagnostic
   was corrupted (outside SRAM bounds). Two arrays left only 64 sampled bytes
   between stack and heap. This is evidence of a serious stack/heap pressure
   risk, not proof of the same failure on physical silicon nor a diagnosis of
   all input cases. JSON handling is deliberately unchanged in this stage.

## Remaining limits

No physical board, camera, robot, MPU6050 response, electrical signal timing,
current, brownout, Wi-Fi driver, actual FreeRTOS scheduler or ESP32 camera
allocator is exercised. No QEMU/Wokwi ESP emulation is claimed. Long-running
real hardware heap/PSRAM/stack watermarks and camera capture still require
bench validation. Tests do not establish why a stock camera froze. Do not
flash hardware solely to run these checks.
