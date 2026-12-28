# ESP32 UART command dispatcher

The UART carries [binary messages](uart-protocol.md) for the supported
command IDs, including [N122 body demand](manual-motion-intent.md), [N123 camera direction](../CAMERA_MOTION.md#manual-camera-arcade-intent-61) and 9600 baud, 8N1. That is at most 960 bytes/s of wire
payload, before device scheduling. Motion, camera, light and read-only polling
must therefore share a bounded scheduler rather than race for FIFO space.

## Policy and scheduling

The one-operator transport gate remains in force. Admission and close
callbacks open/close the dispatcher for the admitted transport; queued
ordinary work and intent are discarded on close, and a priority STOP is
scheduled if motion was active or pending. A generation associated with
the WebSocket at admission is retained on deferred outcome notices so
a notice for an old connection cannot be relabelled for its replacement.

- The ordinary queue contains at most eight frames.
  There is one separate replaceable keepalive, one global STOP slot, and
  two separate latest neutral slots (N122 drive-only, N123 camera-only).
  Global STOP, neutral N102/N120/N122/N123, and explicit N110 clear/programming
  cannot be refused because the ordinary queue is full. Legacy N102/N120
  neutral retains N100 normalization; N122/N123 canonicalize independently.
  N110 retains its tagged reply; until the UNO firmware is known to match it is
  sent as the text STOP.
- A STOP is a barrier: cancel all earlier ordinary requests and pending
  renewals, clear motion intent, and hand off the STOP first. A **new**
  explicit request accepted after a barrier is ordered after it. An
  internal STOP is never aged out. Repeated pending STOP requests replace
  the prior one and the counters account for that. This does not recall
  bytes already on the UART or prove that the UNO executed the STOP.
- N120/N102/N122 absolute manual targets replace older pending absolute
  drive targets unless separated by a legacy discrete motion command.
  N122 stores its signed body demand unmodified; only the UNO mixes it.
  N123 two-axis directional requests supersede only an older pending N123.
  A pending N5/N106 is written first, because a one-axis direction must not
  drop the other axis of a request such as Center. N5/N106
  replaces pending direction and releases its local directional lease on
  handoff. N5 absolute camera targets replace earlier compatible targets, including
  both-axis targets; relative N106 steps and a both-axis request before
  a single-axis request are ordering barriers. Discrete legacy commands
  and RGB operations preserve order within their own domains. Identical
  read-only query frames may coalesce; differently tagged queries do not.
- Priority is global STOP, domain neutral barriers, changed drive target,
  renewal of an already handed-off motion, other actuators, then read-only
  queries. Domain neutral cancels only earlier work in its own stream. A waiting renewal cannot
  keep an older drive target in effect while a newer target is pending.
  Sending a new motion frame itself arms the UNO's lease, so a redundant
  pending renewal is accounted as superseded. No renewal can start motion.
- Ordinary pending work expires after 500 ms, independently of other
  admission activity; an aged drive/renewal cancels intent and schedules
  STOP (drive-only neutral for N122, classic global STOP for legacy modes).
  The ESP32 drive lease is 700 ms for N122 and 1600 ms for other motion. N123 pending work expires after
  300 ms and its independent intent lease after 500 ms; camera expiry schedules
  camera-only neutral. A directional neutral or expired directional lease
  removes pending direction, not a separately accepted finite N5/N106.
  Neither stream nor ordinary traffic renews the other.
  The UNO has independent fallback leases; actual stopping latency is not measured.
- **Lost frames:** a damaged frame is dropped by the UNO. An N120/N122 target
  that the UNO has not confirmed within 100 ms is sent again, up to five times,
  as long as it is the current one. Its reply id carries a number that changes
  with every target, so a late reply to an older one does not count. A release
  (N122 neutral) and N100 STOP have no such reply and are sent twice more, 40 ms
  apart, unless the operator starts something new. `resent` in `/dispatch`
  counts all of these frames.
- A dedicated UART-only FreeRTOS writer task (5 ms nominal tick, 4096-byte
  task stack) owns all writes. It uses complete-frame capacity checks and
  paces ordinary handoffs by byte time; space for the largest canonical neutral frame
  is reserved. The state lock covers only bounded memory/state operations
  and the capacity-checked UART handoff, not socket writes, allocation or
  logging. The network worker/liveness refactor remains #33. No hardware
  timing guarantee follows from nominal tick/byte arithmetic.

`command_dispatch.h` is the scheduler policy and uses opaque bounded bytes
and a classified command. `uno_link.h` supplies that representation, including internal
global STOP and domain neutral frames; `serial_mux.cpp` connects it to cJSON and the UART. Validation remains limited to supported IDs and relevant
existing selector/range checks, not a new strict JSON schema (#1).

## Admission versus execution

The WebSocket now returns a small JSON status separate from the existing
UNO UART replies. Example: `{"dispatch":"accepted","N":120,"ticket":12,"replaced":1}`
means ticket 12 was admitted and one older request was superseded, **not**
that the physical robot has reached a target. `busy` is queue pressure,
`invalid` an unsupported or unrecognized command/selector, `not_owner`
a nonadmitted transport, `no_intent` a renewal without an active
intent, and `uno_firmware` a UNO that does not understand this ESP32. Connectivity-only heartbeats do not consume UART queue slots.
Stock TCP framing and UNO replies are retained without extra status text.

A bounded 16-notice queue publishes generation-tagged `cancelled` or
`expired` outcomes on a best-effort basis, paced outside the UART writer.
Successful UART handoff and superseded outcomes are counted, rather than
sending a second status for every admitted request; existing tagged UNO
responses still arrive for the commands that already support them. The
browser distinguishes sensor pressure from motion rejection, marks uncertain
camera targets, and stops or closes the session if motion/STOP is rejected
or STOP cannot be submitted. No automatic replay is introduced.

An authenticated, admitted operator can read `GET /dispatch` on port 80
(with its session SID), or through the existing authenticated proxy.
Counters are per boot. For accepted requests their conservation relation
(modulo 32-bit counter rollover) is:

`accepted = written + superseded + cancelled + expired + pending`

`written` means handed to the UART API, not an execution acknowledgement.
`pending` counts accepted ordinary, renewal, STOP and domain neutral frames
that are not yet accounted. Internal (boot/expiry/close) STOPs have separate
`stop_requests` / `stop_written` counts; `stop_pending` also covers those.
`high_water`, `writer_waits` (includes ordinary pacing), rejection counters,
`last_written_ticket` and `notices_dropped` (local notice-ring overflow)
help diagnose pressure. Network notification delivery can still fail;
these lifetime counters are the authoritative accounting, not the number
of status messages observed by the browser.

## Validation

`make test` exercises the production bounded scheduler with injected time
and ordinary 9600-baud modeled wire service, simultaneous requests,
coalescing/order, lease and neutral transitions, reconnect, wraparound,
and the acceptance conservation equation. It also checks browser status
handling and authenticated proxy diagnostics. `make build TARGET=s3 DUMMY=1`
and `make build TARGET=wrover DUMMY=1` compile the matched board profiles.
No firmware is uploaded or physical movement performed by these tests;
actual UART, WebSocket, and end-to-end stopping/latency/heap behavior remain
hardware measurement tasks.

Local compile-only resource usage with the pinned ESP32 core 3.2.1:

| Target | Program storage | Static RAM |
| --- | ---: | ---: |
| S3 | 1,106,242 bytes / 3,342,336 | 56,616 bytes / 327,680 |
| WROVER | 1,141,998 bytes / 2,097,152 | 56,856 bytes / 327,680 |

The task stack and runtime allocations are not included in the static RAM
figures. The stock TCP transport's asynchronous outbound/liveness changes
are intentionally isolated in #33.
