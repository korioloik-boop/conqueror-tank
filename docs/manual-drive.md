# Manual drive: bounded PWM, not speed feedback

The UNO accepts N1–4, N102, N120 and the normalized [N122 manual intent](manual-motion-intent.md). For these
modes the requested PWM and actual applied PWM are separate. One 20 ms period
permits up to 8 units of PWM increase or 12 units of decrease per track; a late
loop skips periods rather than making a large catch-up jump. At a reversal, an
output reaches zero and remains zero for at least one full period before an
opposite output can be applied. Full-scale ramp-up therefore takes at least
640 ms, and a full-scale ramp to zero in a reversal takes at least 440 ms.
These are **software duty-cycle limits**, not wheel acceleration measurements.

N100, a zero-both-tracks request, neutral N122, invalid N120/N122 direct UART input, and the existing remote lease
expiry bypass the ramp. They clear pending output and disable the driver; the
existing hardware watchdog remains in place. A single-track zero target while
the other track is active is an ordinary deceleration request. The legacy
N1 single-motor interface is unchanged; N120 remains available for explicit paired targets; N122 is the cockpit body-demand interface.

The current deck's stick dead-zone remains at 0.35 to avoid a new untested
neutral threshold. Outside the dead-zone, the previous abrupt 150/255 minimum
is replaced by a linear 0–255 request. Zero is still a STOP, not a low duty
cycle. There is deliberately no automatically assumed minimum sustainable PWM,
and no claim of equal track speed or RPM. Mechanical breakaway friction and
battery state vary by chassis. The legacy yaw adjustment used to briefly
clear motor PWM before sampling its IMU, and its minimum limit could also
produce a nonzero PWM when a manual speed was zero. By default, in manual straight movement,
the controller uses equal open-loop PWM requests, just like N120; it does
not pulse the motor around sensor reads. An explicitly opted-in N120/N122
straight heading request can use [bounded gyro assistance](manual-heading-assist.md)
without changing the original ramp or stop behavior. The existing sensor modes retain their
own movement logic and were not tuned or extended in this change.

## Verified without hardware

Pinned AVR build after merging the IR removal from main:

| Measure | IR-free main | IR-free + manual ramp |
|---|---:|---:|
| Flash (32,256 bytes) | 26,214 | 26,992 (+778) |
| Static SRAM (2,048 bytes) | 1,051 | 1,065 (+14) |
| Flash free | 6,042 | 5,264 |
| SRAM remaining for stack + heap | 997 | 983 |

Earlier this isolated change also compiled with IR still present (32,026 bytes
flash / 1,319 bytes static SRAM); IR remains removed in the merged source.
Neither figure measures runtime stack, heap, jitter, or physical motion.
The manual ramp change does not modify JSON or restore the IR library.
Integration with subsequent features requires repeating the size checks.

`make test` exercises the production ramp on a host, including repeated
commands, independent targets, decreases, reversal through zero, a delayed
loop, time rollover, terminal STOP, and lease expiration. Browser checks run
the embedded page's actual stick mapper. Existing regression tests still run.
This is not physical validation or a claim that the timer model captures the
UNO loop's worst-case latency.

The measured dead-zone, sustainable duty cycle per track and direction, real
wheel smoothness, battery current and temperature remain **hardware follow-up**.
They cannot be inferred from this software model. Calibration is deferred until
the owner can measure the unladen, secured educational robot in a safe setup;
do not automatically compensate with a larger startup pulse or enable any
new autonomous motion based on these tests.
