# UNO peripheral scheduling

Issue #34 (parent #27). Scope: the pinned ATmega328P UNO sketch; no changes to
UART JSON, baud rate, command IDs/reply tags, LED refresh cache (#43), camera
limits, or manual-motion ramp parameters.

## Foreground schedule

The loop checks the existing remote safety state, cheap mode-button input,
serial intake and safety again before manual/camera updates. Peripheral
maintenance follows; another safety check precedes the existing legacy mode
handlers. This is cooperative scheduling, not preemptive real time.

| Task | Nominal cadence / work per pass | Freshness and remaining waits |
| --- | --- | --- |
| UART and safety | Each loop, before maintenance | Existing parser/ACK writes and wire rate unchanged; Serial TX can still wait for buffer space |
| Manual/camera | Existing tick periods, before maintenance | Existing lease, ramp and servo policies unchanged |
| Line sensors A0–A2 and ground status | One three-channel snapshot every 10 ms | N22/N23 and the existing line-mode/standby handlers use the same cached values; ADC conversion still synchronous (~104 us per channel at the default ADC clock) |
| Battery A3 | One sample every 11 ms | 250 consecutive low samples confirm low voltage (~2.75 s); a good sample clears it and resets the count |
| Ultrasonic, ordinary manual/standby | One background ping every 200 ms; D12 pin changes record echo timestamps | N21 immediately reads the latest completed result (typical cache age <= 200 ms plus up to a 12 ms window and scheduling); no foreground echo wait, existing 150 cm sentinel when no usable echo |
| Ultrasonic, legacy sensor modes | Follow mode refreshes every 60 ms; obstacle mode requests a fresh measurement at existing check points (minimum 60 ms between pings), with 200 ms background refresh between checks | Existing decision thresholds and mode timings retained; a check may now wait for the next eligible ping/result without preventing other loop work |
| RGB | Existing color/brightness cache; low-battery standby red/black phase advances from time rather than `delay(30)` twice | Actual changed single-pixel WS2812 frames still briefly mask interrupts; no duplicate status frame writes |
| MPU6050 boot | Up to 11 probes spaced >=10 ms apart, then four register configuration steps | No unbounded startup wait or 100-read burst; uses AVR Wire 2.5 ms internal wait timeout with peripheral reset enabled |
| MPU6050 stationary calibration | One healthy gyro sample per step, >=2 ms apart, 100 samples total; afterwards one every 20 ms to follow drift | Only in a commanded idle mode; pause/reset the partial sum when leaving it. A window with movement is dropped. A failed read during the later refresh only drops its window. A failed initialization/calibration stops maintenance attempts for that boot |
| Legacy yaw read | Existing demand-driven heading code, normally >=10 ms between reads | Read only after calibration; Wire calls remain synchronous and bounded by the configured internal waits; no integration of failed reads |

The periodic scheduler uses unsigned elapsed time and does not perform catch-up
bursts. The sonar trigger still needs a fixed 2+10 us pulse. Its echo window
is asynchronous, with only short atomic sections for ISR/foreground handoff;
Timer1 remains owned by Servo. PCINT4 on D12 matches this UNO shield. An open
range/unsupported echo still maps to 150 cm **for legacy N21 telemetry**,
not a new wire error code. N21 can return the initial sentinel before the
first result. Internally, no usable return (including a distance outside
the represented range) is distinct from a measured 150 cm. Obstacle and
Follow stay stopped with no valid result or a sample older than 250 ms;
an open area that provides no echo is therefore also treated conservatively.
The normal polling continues. Leaving Follow resets its search phase, and
its existing search always ends stopped.
The ordinary standby now pings continuously rather than waiting for N21;
that is an explicit 5 Hz freshness/power trade-off.

The MPU steps preserve the stock X-gyro clock, +/-250 deg/s gyro, +/-2g
accelerometer and wake register settings, using checked byte counts instead
of the previous unchecked reads. A healthy MPU6050 reports WHO_AM_I 0x68.
Each config step may require up to three Wire calls (read address, read
data, write register). 2.5 ms is the core's *per-internal-wait* timeout,
not a hard total bound on the application loop. Existing yaw calculation
and legacy mode thresholds/turn timing are not redesigned.

## Reproduction and measured regression evidence

With the pinned tools, no physical device required:

```sh
make test
make build TARGET=uno
tools/test_uno_simavr.sh
tools/test_uno_camera_simavr.sh
tools/test_uno_led_simavr.sh
tools/test_uno_peripheral_simavr.sh
```

The optional simulator scripts use Linux libsimavr and the actual generated
ELF. Standard CI remains Windows-only automatically; the existing manual
Linux/macOS workflows are unchanged.

Baseline commit `9bbb8a54a5e1` compared with this change (Arduino CLI 1.2.2,
AVR core 1.8.6, FastLED 3.6.0, Servo 1.2.2):

| Metric | Baseline | This change |
| --- | ---: | ---: |
| Flash bytes (max 32,256) | 27,002 | 26,566 |
| Static SRAM bytes (max 2,048) | 1,094 | 1,020 |
| ADC conversions in 1 s simulated idle | 7,755 | 387 |
| Ultrasonic pings in 1 s simulated idle | 0 | 5 |

This is 95% fewer ADC conversions in the simulated idle interval, **not** a
claim of measured physical CPU utilization or actual loop latency. Both ELF
versions returned the same ordinary simulated range (39 cm from a nominal
40 cm pulse), obstacle status and line readings (409/306/204) with the
existing JSON-tagged commands. The chassis stayed idle. The new host test
executes the real MPU initialization/calibration code against a healthy
register fixture, verifies one register operation per tick, independent
calibration sums and ordinary idle scheduling. The AVR tests use the
existing I2C register stub; they do not establish physical gyro behavior
or I2C recovery timing. `--observe` on the peripheral simulator script
allows comparing the old ELF without asserting the new cadence.

Actual sensor accuracy, range freshness in legacy sensor modes, I2C
availability, interrupt jitter (including FastLED/Servo), and end-to-end
physical timing remain unmeasured. Flash and static SRAM measurements do
not measure stack/heap high-water or memory leaks. No hardware upload or
physical movement test was performed.
