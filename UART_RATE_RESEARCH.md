# UART baud-rate investigation (#29)

**Status: theoretical research complete; physical measurements pending.** This
report describes main at `24b042ba9a23c6e068fb4c5e01e74a0f9e58441f` (after
#26). Neither the production baud nor the JSON protocol is changed. The
recommendation is a candidate for measurement, not an approved configuration.
Use #27 to assess receiver/dispatch saturation separately and #28 to compare
serialization formats separately. Do not mix those changes into the first
baud-only comparison.

## Confirmed configuration and open hardware questions

| Item | Evidence |
| --- | --- |
| Arduino UNO R3 / ATmega328P, nominal 16 MHz, shield V1.1/TB6612 | Owner-confirmed board; [Arduino UNO specification](https://docs.arduino.cc/hardware/uno-rev3/) |
| ESP32-S3-WROOM-1, 8 MB flash and 8 MB octal PSRAM; 40 MHz crystal | Owner's module markings and esptool identification; [WROOM-1 datasheet](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf) |
| UNO UART | `Serial.begin(9600)` in [ApplicationFunctionSet_xxx0.cpp](ConquerorCar_Driver_20220311/ApplicationFunctionSet_xxx0.cpp); native hardware UART on D0/RX, D1/TX, shared with the USB serial bridge |
| S3 UART | [config.h](esp32-cam-sta/config.h) has `UNO_BAUD=9600`; [serial_mux.cpp](esp32-cam-sta/serial_mux.cpp) starts `Serial2` with 8N1 and [board_profile.h](esp32-cam-sta/board_profile.h) selects S3 RX GPIO3 / TX GPIO40 |
| ESP USB and UNO programming | The ESP debug `Serial.begin(115200)` is not the inter-board UART rate. The UNO UPLOAD/CAM switch separates the receive path for programming; Arduino's UNO profile uses a separate [bootloader upload rate](https://github.com/arduino/ArduinoCore-avr/blob/1.8.6/boards.txt#L70-L100). See [BUILD.md](BUILD.md). |

The official [ELEGOO schematic archive](https://github.com/elegooofficial/ELEGOO-Conqueror-Robot-Tank-Kit/blob/main/Schematic%20diagram.zip)
contains *V1.0* UNO shield and ESP32-WROVER camera diagrams. The V1.0 diagram
uses a four-pin UART connector (D1/TX, D0/RX through the switch, GND, +5 V)
and the DRV8835 driver. It does **not** establish the owner's V1.1/TB6612
or S3 camera electrical implementation. The manufacturer's 2022 tutorial
download was unavailable during research. The owner previously confirmed USB
programming works after selecting UPLOAD/CAM correctly. Actual signal levels,
level translation, clock accuracy, noise and cable bandwidth of this exact
assembled kit remain unmeasured.

### Clock and electrical limits (datasheet facts, not board measurements)

- The [reference Arduino UNO R3](https://docs.arduino.cc/retired/boards/arduino-uno-rev3-with-long-pins/) uses a 16 MHz ceramic resonator. Murata specifies
  the reference [`CSTCE16M0V53-R0`](https://www.murata.com/~/media/webrenewal/products/timingdevice/ceralock/nem/comparison/dr-e17-0030.ashx?la=en)
  at ±0.5% initial tolerance and ±0.3% temperature shift; do not assume the
  owner's ELEGOO board has that exact resonator or calibration. The [ATmega328P
  datasheet](https://ww1.microchip.com/downloads/en/devicedoc/atmel-7810-automotive-microcontrollers-atmega328p_datasheet.pdf#page=157),
  tables 19-2/19-3, gives recommended individual receiver error of ±2.0% at
  normal speed and ±1.5% at double speed for eight data bits. Its full operational
  mismatch limits are approximately −4.54/+4.58% and −4.00/+3.90% respectively.
  The recommended budget assumes each end takes a share of the total error;
  it is not a hard fail threshold. Oscillator and divider errors both matter.
- Espressif's [S3 reference design](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/schematic-checklist.html)
  recommends a 40 MHz crystal within ±10 ppm; the WROOM module schematic lists
  that specification too. The nominal XTAL and fractional UART divider errors
  are calculated below, not measured XTAL tolerance or line noise.
- UNO D0/D1 use the 5 V TTL interface of the reference board; ESP32-S3 module
  GPIOs are 3.3 V. At nominal 3.3 V the S3 [DC characteristics](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf#page=27)
  limit GPIO high input to VDD + 0.3 V and guarantee output high ≥0.8 VDD under
  the specified high-impedance load. The [ATmega328P input specification](https://ww1.microchip.com/downloads/en/devicedoc/atmel-7810-automotive-microcontrollers-atmega328p_datasheet.pdf#page=258)
  requires ≥0.6 VCC for an input high. At 5 V versus 3.3 V, direct UNO TX can exceed the S3 input limit;
  direct S3 TX cannot guarantee the UNO input-high threshold under the stated
  worst-case specifications. Do not directly attach 5 V adapters to the S3
  ([Espressif warning](https://docs.espressif.com/projects/esptool/en/latest/esp32/esptool/serial-connection.html)).
  Do not assume the older shield schematic matches the assembled V1.1 kit or
  modify its wiring. A qualified owner must first verify the actual interface
  and appropriate measurement equipment before a physical test.

## Reproducible theoretical rates

[Arduino AVR 1.8.6 HardwareSerial::begin](https://github.com/arduino/ArduinoCore-avr/blob/1.8.6/cores/arduino/HardwareSerial.cpp#L117-L138)
computes UBRR with integer division and normally enables U2X. It deliberately
uses normal speed for 57,600 baud at 16 MHz. AVR actual rate is `F_CPU /
(divisor * (UBRR + 1))` with divisor 8 (U2X) or 16. The values below reproduce
this implementation, not a separately optimized divider; the nominal 16 MHz
case corresponds to the datasheet table 19-12.

[Arduino ESP32 3.2.1 HAL](https://github.com/espressif/arduino-esp32/blob/3.2.1/cores/esp32/esp32-hal-uart.c#L802-L823)
chooses XTAL where supported; the S3 has three UARTs, a 128-byte FIFO and a
controller rate rating of 5 Mbps in [ESP-IDF](https://github.com/espressif/esp-idf/blob/858a988d6e/components/soc/esp32s3/include/soc/soc_caps.h#L412-L421).
Its [divider implementation](https://github.com/espressif/esp-idf/blob/858a988d6e/components/hal/esp32s3/include/hal/uart_ll.h#L223-L243)
uses an integer predivider and a 4-bit fractional UART divider. The official
[Arduino package index](https://espressif.github.io/arduino-esp32/package_esp32_index.json)
selects the `idf-release_v5.4-858a988d-v1` libraries for 3.2.1. The ESP rate
column uses a nominal 40 MHz XTAL. A controller rating is not a qualified board
or harness speed. Signed errors compare each calculated rate to the requested
rate; the actual end-to-end mismatch also depends on physical clock variation.

| Requested | AVR U2X / UBRR | AVR actual | AVR error | ESP actual | Nominal payload B/s per direction | 50-byte wire time | Time to fill empty UNO software ring from ESP | Max bytes arriving in 12 ms* |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 9,600 | 1 / 207 | 9,615.38 | +0.1603% | 9,600.10 | 960 | 52.08 ms | 65.62 ms | 12 |
| 19,200 | 1 / 103 | 19,230.77 | +0.1603% | 19,200.19 | 1,920 | 26.04 ms | 32.81 ms | 24 |
| 38,400 | 1 / 51 | 38,461.54 | +0.1603% | 38,401.54 | 3,840 | 13.02 ms | 16.41 ms | 47 |
| 57,600 | 0 / 16 | 58,823.53 | +2.1242% | 57,600.58 | 5,760 | 8.68 ms | 10.94 ms | 70 |
| 76,800 | 1 / 25 | 76,923.08 | +0.1603% | 76,803.07 | 7,680 | 6.51 ms | 8.20 ms | 93 |
| 115,200 | 1 / 16 | 117,647.06 | +2.1242% | 115,211.52 | 11,520 | 4.34 ms | 5.47 ms | 139 |
| 230,400 | 1 / 8 | 222,222.22 | −3.5494% | 230,464.53 | 23,040 | 2.17 ms | 2.73 ms | 277 |
| 250,000 | 1 / 7 | 250,000.00 | 0.0% | 250,000.00 | 25,000 | 2.00 ms | 2.52 ms | 300 |

\*8N1 requires ten line bits per byte. The last two columns model a continuous
stream into an initially empty software ring with UART interrupts still able
to service incoming data. They are conservative arrival-rate calculations,
not a cycle-accurate simulation, queue trace, or predicted loss count. Real
arrivals are bursty, a ring can already contain bytes, and hardware FIFO and
interrupt behavior matter. Use `rates` below to reproduce all columns plus
ESP divider/error. Higher rates than 38,400 are reference calculations only.

## The buffer bottleneck and current workload

- Arduino AVR core [allocates 64 bytes each to RX and TX](https://github.com/arduino/ArduinoCore-avr/blob/1.8.6/cores/arduino/HardwareSerial.h#L40-L54)
  on UNO. The [RX ring implementation](https://github.com/arduino/ArduinoCore-avr/blob/1.8.6/cores/arduino/HardwareSerial_private.h#L102-L124)
  reserves a slot to distinguish empty and full: 63 bytes usable. It silently
  drops new bytes when the ring is full. Missing replies alone do not identify
  software overflow, framing errors, or another cause. The UNO hardware itself
  has a small two-level receive buffer (ATmega datasheet §19.7.4).
- The UNO application assembles a frame in `SerialPortData[96]`, completing at
  most one frame per loop. `pulseIn` in the range sensor can wait up to 12 ms;
  normal range telemetry caches a reading for 200 ms. Other loop work (sensor
  reads, mode processing, RGB LED updates, output) can also delay draining the
  ring. FastLED clocks one RGB LED, not an arbitrary number; measure the
  actual interrupt and loop delays instead of assuming they are zero. At
  38,400 the isolated 12 ms arrival estimate fits in an empty ring, but other
  work/backlog may not. At 115,200 even that simple condition can exceed it.
- [ESP serial core defaults](https://github.com/espressif/arduino-esp32/blob/3.2.1/cores/esp32/HardwareSerial.cpp)
  are a 256-byte software RX buffer and no additional software TX buffer.
  Current mux checks `availableForWrite()` and rejects frames it cannot fit;
  it drains at most 128 UNO bytes per pump. It does not expose a complete
  queue/error counter for this research. The UNO-side ring high-water and
  hardware framing/overrun metrics likewise require instrumentation, not a
  guess based on a client timeout. Plan those with #27; do not increase buffer
  sizes blindly on the 2 KiB UNO.
- The camera MJPEG stream is sent over Wi-Fi, **not UART**. Video consumes ESP
  networking/CPU time and can affect handling, but increasing UART speed
  cannot increase camera FPS by itself. With no movement, the existing
  browser/proxy sends a 23-byte range query about once per 700 ms. In ordinary
  cockpit use, compact frames have sizes around 17 (lease update), 31 (camera
  adjustment), and up to 49 bytes (combined track state). At the reviewed #26
  baseline, analog updates and camera ticks are spaced 150 ms, lease updates
  350 ms; unchanged commands are coalesced. An illustrative continuously
  changing sample has one 49-byte frame and two 31-byte adjustments per 150 ms,
  plus the 17-byte/350 ms and 23-byte/700 ms updates: about 821 B/s towards UNO
  (86% of the 9,600 nominal capacity versus 21% at 38,400). One active camera
  axis would be lighter. This is a calculation, not a measured traffic trace;
  other events, sources, responses, and actual human input vary. A 49-byte
  frame alone takes about 51.0 ms at 9,600 and 12.8 ms at 38,400, excluding
  queues, parsing and response time.

## Reproduction without hardware

Python 3.11+ standard library only. From the repository root:

```powershell
py -3 tools/uart_rate_research.py rates
py -3 -m unittest discover -s tests -p test_uart_rate_research.py -v
py -3 tools/uart_rate_research.py template | Set-Content -Encoding utf8 observations.csv
```

Linux/macOS equivalents:

```sh
python3 tools/uart_rate_research.py rates
python3 -m unittest discover -s tests -p test_uart_rate_research.py -v
python3 tools/uart_rate_research.py template > observations.csv
```

There is no serial/network code in this tool: `rates` is an arithmetic table,
`template` emits only a header, and the unit tests use strictly offline CSV
fixtures. The standard `make test` includes these tests. The unchanged firmware
profiles continue to compile at 9,600. Existing simavr tests are useful for
logic regressions at that rate but cannot establish serial electrical quality,
physical clock accuracy, Wi-Fi timing, or faster baud operation on this board.
No alternate candidate firmware is deployed by this research.

## Owner-participating physical study (not performed)

No physical operation is authorized by this report. For any future session,
confirm the exact board interface and signals, keep the platform stationary
with motor and servo actuation physically disabled, and arrange a safe bench
with the owner before changing anything. Use the already-installed paired
9,600 firmware as the baseline. Keep the known-good revision, both local
firmware build manifests, and private settings available for rollback. Do not
publish credentials or firmware images containing them. Future owner-approved
candidate builds must set both ends to the same application rate from the same
revision and pinned toolchain; never compare a mixed-rate pair, never repurpose
the bootloader baud, and never inject bytes from the shared USB serial bridge
while in CAM. This PR supplies no flashing or active command-sending tool.

For each candidate, **first** 9,600, then 19,200, then 38,400, keep the same
configuration, sensor scene, camera settings, observation point, temperature
and supply. Capture two separate ordinary read-only runs for each condition:

1. `idle`: one ordinary read-only range query/reply sequence at the existing
   ~700 ms cadence, with video not being viewed. No movement or actuator
   commands; only one outstanding measured query so response pairing is
   unambiguous. Record a fixed response deadline before starting (use the
   same deadline in every run).
2. `video`: repeat the same query/reply sequence while viewing one normal video
   stream with unchanged camera settings. Keep the robot stationary and
   actuators disabled. Use only normal supported telemetry; this is not an
   artificial flood or fault-injection workload.

Use a sufficient observation count, e.g. 1,000 normal queries per run (about
12 minutes at ordinary cadence), and preserve raw observation logs for independent
repeatability. The above conditions establish read-only transport and video
coexistence. A separate owner-authorized stationary mixed-control processing
assessment remains necessary to characterize the full workload; the read-only
results must not be extrapolated to that workload. Stop evaluation of further
rates if signal levels are unsafe, the pair fails ordinary operation, errors
or unexplained losses appear, or latency gets worse; keep the known-good pair.
Do not turn this into a high-rate fault test.

Prefer passive observation of both existing UART directions on the correctly
rated measurement instrument, with timestamps from the same clock. A qualified
owner should observe signal voltages/edges, bit duration, and decoded frame
boundaries. UART wire latency is first request bit to final reply bit, while
client round-trip is send to received reply (includes Wi-Fi and software queue
latency); capture each in a different run/evidence category. The UNO USB
bridge shares the serial interface whereas the S3 native USB/debug channel is
separate. Do not open the UNO serial monitor to send traffic or reset it in the
middle of a CAM capture. Such activity would confound results.

Record the following alongside each raw capture:

- Exact board revisions, firmware commit, application baud on **both** MCUs,
  pin/profile, core versions and build hashes, instrument and observation point.
- Date, temperature, supply, confirmed measured logic levels/bit timing at both
  receiving sides, camera settings, network path and viewer count; note any
  unobserved values as unknown rather than presumed nominal.
- Request count, matched replies, missing by fixed deadline, invalid reply,
  late/unmatched traffic separately, timings, capture duration. Record queue
  peaks and UART framing/parity/overrun events if independently observable;
  note the counter definition, source, resolution and missing intervals.
- AVR software-ring high-water / drops and application framing errors are not
  available as complete counters in the current production firmware. Mark
  them unknown until #27 or separate approved diagnostic instrumentation can
  observe them. A passive decode alone cannot prove the receiver software did
  not drop something. Verify that observation itself did not affect behavior.

### Offline capture summary

Fill the header created by `template` using previously captured observations.
No measurements are included here. Each row represents one read-only request.
Use distinct run IDs for separate repeats, baud, scenario, and evidence.
The script does not read hardware or interpret raw analyzer waveforms.

| CSV column(s) | Meaning |
| --- | --- |
| `run_id`, `request_id` | Nonempty unique request ID within the run; same run only for one baud, observation point and scenario. |
| `evidence` | Explicitly `physical-uart`, `physical-host`, `simulator`, `host` or `synthetic`. Never label offline fixtures physical. |
| `baud`, `scenario` | Requested nominal baud, descriptive condition such as `idle` or `video`. |
| `sent_ms`, `finished_ms` | Monotonic timestamps in ms relative to capture start at the **same** point. Finish is the matched reply end, invalid reply observation or fixed-deadline expiry. No overlapping measured requests within a run. |
| `request_bytes`, `reply_bytes` | Bytes actually observed for the transaction at that point. A timed-out request with no observed reply has 0 reply bytes. Do not conflate client message bytes with UART bytes. |
| `outcome` | `ok`, `missing` or `invalid`, based on actual observed/matched reply; record any late/unmatched frames separately. |
| `uno_rx_peak_bytes`, `esp_rx_peak_bytes` | Optional observed software RX high-water over the relevant interval. UNO value 0–63 for this reviewed implementation. Blank if not instrumented. |
| `uno_uart_errors_delta`, `esp_uart_errors_delta` | Optional increments of the defined UART error counters since the preceding measured interval (first row from run start); specify which errors are counted in capture notes, avoid overlapping windows. Blank if not instrumented. |

```powershell
py -3 tools/uart_rate_research.py summarize observations.csv
```

The output JSON groups by run. It gives counts, unsuccessful proportion,
observed request/reply bytes per second across the first-send to last-finish
window, and success-only nearest-rank p50/p95/p99 latency. Those rates describe
observed transactions, **not** total link utilization or proof of queue health.
Do not compare host round-trip and physical UART latencies as the same measure.
Unknown counter results are `null`; even one unobserved interval prevents an
aggregate from being presented as complete. No successful replies means no
latency estimate, not zero. The summarizer does not choose a baud automatically.
Keep raw traces and notes with the summaries; a limit of zero *observed* failures
is not proof of failure-free behavior.

## Recommendation and outstanding evidence

**Keep 9,600 as production default.** Try 19,200 then 38,400 in a future
owner-approved matched pair; 38,400 has substantially lower wire time than
9,600 with the same small nominal AVR divider error and materially more
receive-ring headroom than 115,200. Higher values have either larger clock
mismatch or less receive time, even where divider error is zero. Faster rates
should be considered only after the actual physical and queue evidence.

Selection requires repeated comparable physical captures showing safe logic
levels, reliable ordinary request/reply operation, no unexplained loss/errors,
latency distribution improvements or no regression, and an adequate queue
margin in the full relevant ordinary workload. If the measured ring/dispatch
margin is inadequate, #27 must address that before a higher default is chosen.
Compare the same JSON frames first; #28 is a separate binary-format experiment.

| Rate / condition | Offline calculation | Physical latency/loss/line quality | Queue/error counters | Status |
| --- | --- | --- | --- | --- |
| 9,600 baseline, idle/video | Complete | Not measured | Unknown | Pending owner capture |
| 19,200, idle/video | Complete | Not measured | Unknown | Pending approved paired trial |
| 38,400, idle/video | Complete | Not measured | Unknown | Candidate only |
| Higher rates | Reference only | Not measured | Unknown | Defer |

No actual board test, physical speed qualification, firmware rate change, or
binary protocol migration has occurred. Issue #29 stays open until owner-led
physical evidence, queue/dispatch evaluation, and a subsequent paired-firmware
rate decision satisfy its acceptance criteria.
