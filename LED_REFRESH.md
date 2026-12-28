# Idle LED refresh and possible tilt-servo jitter (#40)

**Observed on hardware (owner report):** the vertical SG90 twitches slightly on
an otherwise idle ELEGOO robot, even with browser/controller closed. Horizontal
servo twitching was not reported. This patch removes a plausible software
contributor; the physical symptom and its cause have not been verified.

## What the code did

On main `e52591fdeb333edbbaaf7acac4dd990dd46bddda` (after #37/#39), every
`ApplicationFunctionSet_RGB()` call sent `FastLED.clear(true)` to the single
WS2812/NEOPIXEL status LED on D4. Idle breathing then sent violet again, even
when its brightness did not change. Persistent RGB also repeated a transfer;
the all-LED selector did `showColor()` followed by `show()`, which sent the old
pixel buffer again. The [FastLED 3.6.0 AVR implementation](https://github.com/FastLED/FastLED/blob/3.6.0/src/platforms/avr/clockless_trinket.h#L120-L179)
actually masks interrupts for the LED data transmission. The [library's
interrupt guidance](https://github.com/FastLED/FastLED/wiki/Interrupt-problems)
discusses interference with interrupt-dependent work on AVR. [Servo 1.2.2](https://github.com/arduino-libraries/Servo/blob/1.2.2/src/avr/Servo.cpp#L50-L84)
uses timer interrupts for the servo pulse edges. A delayed edge during an LED
transfer is plausible even when neither servo target changes.

## Minimal change

- Route all actual LED wire transfers through one RGB/brightness cache.
  The initial frame is always sent; subsequent identical requests do not
  transmit. The one shield LED retains its displayed pixel until it changes.
- Preserve the existing standby violet breathing progression, mode colors,
  low-voltage red/black timing and precedence, timed RGB completion/ACK,
  persistent RGB and N105 brightness changes. Explicit clear/STOP still
  clears the custom lighting request and renders black before the next status.
  On the single LED, both index 0 and the all-LED selector display the
  requested color. Nonexisting indices/modes remain blank as before.
- Remove the incidental black-before-color flashes and the all-LED double
  transmission. FastLED may also use temporal dithering when refreshed rapidly;
  the latched color at very low brightness may look slightly different without
  those duplicate sends. We do not restore redundant traffic to drive dithering.
- No change to servo attach/holding behavior, calibrated limits or 45 deg/s
  target update, motor/lease/STOP logic, UART/JSON, or ESP firmware. No broader
  scheduling change from #34. Intentional LED color/brightness changes still
  transfer data and can still mask interrupts for a short time.

## Transfers stay between servo pulses

A changed colour still masks interrupts for about 30 us. In a simulated
60-second idle run of the deduplicated firmware, 3 of 6,000 servo pulses were
18-41 us too long, each overlapping an LED transfer. That is roughly 2-4
degrees of commanded angle. An LED change now waits for the gap after both
servo pulses, normally under 5 ms. Skipped requests are not queued: the main
loop requests the current colour again on its next pass. A colour that is
replaced within that wait is not sent.

`tests/simavr_led.c` checks that no LED transfer overlaps a servo pulse. This
is simulator evidence; the owner's idle twitch (#40) is not yet confirmed fixed.
The stepped commanded motion in #45 is a separate effect.

## Verification

Pinned Arduino CLI 1.2.2, AVR core 1.8.6, FastLED 3.6.0, Servo 1.2.2;
identical `uno` profile and flags from `tools/firmware.json` on both builds.

| Actual compiled size (bytes) | Before | RGB dedup | Difference |
| --- | ---: | ---: | ---: |
| Flash used / 32,256 | 27,400 | 27,002 | −398 |
| Static SRAM used / 2,048 | 1,089 | 1,094 | +5 |
| Stack + heap space before runtime allocation | 959 | 954 | −5 |

`make test` passed all 40 Python tests (including the new C++-backed cache
check), browser and host C++ regressions. The existing UNO and camera simavr
suites passed, including their lighting/lease/STOP and camera holding checks.
The cache test covers repeated equal requests, all color/brightness changes,
red/black phase transitions, clearing, and reinitialization. Low-voltage
hardware behavior was not measured; the existing phase timing and precedence
logic remain in place.

New optional `tests/simavr_led.c` observes the compiled production ELF on an
ideal virtual ATmega328P with an ordinary simulated healthy battery (A3) and
virtual MPU stub. It issues no track or camera movement commands. A 1-second
steady-idle trace after startup gave:

| Simulated GPIO observations | Before | After |
| --- | ---: | ---: |
| Complete 24-bit LED frames | 399 | 32 |
| Pan pulses; min..max width | 50; 1471..1472 µs | 50; 1471..1472 µs |
| Tilt pulses; min..max width | 50; 1471..1502 µs | 50; 1471..1475 µs |

About 92% fewer LED transfers in that virtual trace, while the breathing
brightness changes still occurred. The observed tilt pulse-width spread
narrowed from 31 µs to 4 µs. This is a **simulated** timing observation, not
physical proof that the owner's servo twitch is fixed. The same candidate
simulator trace verified actual LED pixel transmission, no duplicate writes
for steady custom color, exactly one refresh on a brightness change, finite
RGB expiry, explicit programming clear, and normal standby return without
chassis movement. The owner's physical camera mass, power supply, servo
feedback, electrical noise and mechanical load are not modeled.

Reproduce the candidate's tests on Linux after a normal UNO build (simavr
packages as in [BUILD.md](BUILD.md)):

```sh
make test
make build TARGET=uno
tools/test_uno_led_simavr.sh
```

Compare the idle trace from the known previous UNO ELF without asserting the
new dedup behavior: `tools/test_uno_led_simavr.sh /path/to/old.elf --observe`.
The passive check is also part of the manual `uno-linux` CI suite; the automatic
Windows-only policy is unchanged. No board was flashed or physically operated.

FastLED's default refresh limit is switched off for the same reason: a second
colour change within 2.5 ms used to wait inside FastLED after the gap check and
could then start in the middle of a pulse.
Instead, the firmware itself skips an update less than 300 us after the previous
transfer, because the LED needs a 280 us pause, and repeats it on a later loop.

## Owner A/B comparison (still pending)

With the owner participating, keep the platform stationary on a secure stand,
no drive commands, and use the known-good paired firmware and same camera
position, mount/load, supply and cable conditions for both observations. Close
browser/controller and compare idle twitching before and after the UNO-only
patch. See [BUILD.md](BUILD.md) for existing build/rollback workflow; retain the
old local firmware. There is no reason to replace the ESP image just for this
change. Check that intentional status/brightness changes remain visible.

If twitching remains, measure actual holding PWM pulse timing and servo supply
voltage with suitable equipment under ordinary static load, and inspect power/
ground connections, camera mounting/load and servo mechanical feedback. A
steady PWM signal does not rule out a power/servo problem. Do not detach the
holding tilt channel or alter calibration as a speculative cure. Keep #40 open
until the owner's stationary comparison establishes the actual result.
