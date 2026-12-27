# UNO command state ownership

The UNO has separate manual-drive mode/ramp, camera target, and custom RGB
request state. Sensor queries report existing sensor values (the range
query retains its existing read/cache path). A peripheral operation does not
change the common motion mode, update the motor lease, or modify the camera
target. The existing JSON wire format, baud rate and response tags are
retained.

| Supported command | Intended state effect |
| --- | --- |
| N1, N2, N3, N4, N102, N120, N122 | Select/modify manual motion. A timed N2 finishes at its own deadline; neutral/stop inputs retain their original motor-stop behavior. |
| N101 and local mode button | Explicitly select a pre-existing operating mode. No new autonomous behavior is added. |
| N100, N110 | Explicit clear-all: stop the motor outputs, clear the motion lease and custom RGB request, and enter standby/programming respectively. Stop and hold directional camera mode; existing absolute target behavior is retained. |
| N121 | Renew an already active, unexpired remote-motion lease; never starts motion. |
| N5, N106 | Set/nudge the independent camera targets, replacing directional mode, not the drive mode or lease. |
| N123 | Renewable two-axis manual direction, bounded local rate and separate 600 ms lease. Both zero cancels directional mode and brakes to hold without changing drive. |
| N7 | Timed custom RGB request; at completion, release the override and acknowledge the original H tag exactly once. T=0 remains an indefinite request without a completion acknowledgement. |
| N8 | Persistent custom RGB request until replaced by N7/N8 or explicitly cleared. Immediate acknowledgement as before. |
| N105 | Adjust requested LED brightness only. |
| N21, N22, N23 | Read/query ultrasonic, line-tracking and ground status respectively. No motion mode/lease or camera target change. |

Custom RGB commands no longer cause the manual ramp to cancel or enter
programming mode. Drive mode indicators are used when there is no RGB
override. Low-battery status indications take precedence while the warning
is active. The RGB request's deadline still progresses while the warning
is shown. Legacy RGB rendering, sensor acquisition, and other peripheral
timing are not redesigned here.

Replacing a timed RGB request or explicitly clearing it cancels its pending
completion. The H tag for N7 and for finite N2 is captured at acceptance,
rather than taking the tag of whatever query/heartbeat arrived later.
Only one pending timed tag of each kind is retained, subject to the existing
95-byte command frame bound. These use Arduino String storage with reusable
capacity; longer tags may allocate, so the static SRAM count is not a
runtime heap/stack or leak measurement. No JSON/parser schema changes are
included (#1). Local UNO motion lease expiry does not cancel unrelated camera or RGB
targets; an explicit N100/N110 clear-all (including a transport-issued
N100) still cancels RGB as documented above.

## Validation

- `make test` exercises the independent RGB timer (replacement, wrap,
  exact deadline, completion once, zero duration and explicit cancel).
- `make build TARGET=uno` builds the real pinned AVR profile.
- The existing optional Linux CPU-level tests `tools/test_uno_simavr.sh`
  and `tools/test_uno_camera_simavr.sh` now include ordinary LED/sensor
  commands interleaved with manual motion and pan/tilt targets. The virtual
  UNO's standby pin remains active through those operations; explicit stop,
  intentional timed completion and lease expiry still stop. Simulated
  UART output verifies the actual timed RGB and timed motion reply tags.
  The original main ELF fails the ordinary N22 interleaving regression.

These are host and virtual CPU checks, not physical measurements of the
LED color, motors, camera, voltage warning, current or runtime memory.

Pinned AVR build compared to main 24b042ba:

| Metric | Baseline | Isolated command state |
| --- | ---: | ---: |
| Flash | 27,168 | 27,400 (+232) |
| Static SRAM | 1,080 | 1,089 (+9) |

UNO capacity is 32,256 bytes program storage and 2,048 bytes SRAM. The
new build leaves 4,856 bytes flash and 959 bytes for stack/heap; actual
runtime memory usage remains a separate measurement.
