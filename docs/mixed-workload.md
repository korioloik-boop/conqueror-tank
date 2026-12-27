# Mixed-workload diagnostic (issue #35)

There are two deliberately separate kinds of evidence: a **deterministic host
model** of ordinary simultaneous input through the production bounded queues,
and **passive observations** of an existing cockpit session. Neither derives
actuator position, speed, arrival at a target, or physical stopping time from
an ACK. Neither workflow uploads firmware, connects a second operator, or
automates input to a device. No fault injection is part of this workload.

## 1. Repeatable host-only baseline

From the repository root, using the same C++17 compiler and Python as the
normal host tests:

```sh
python tools/mixed_workload.py --output build/mixed-workload.json
python tools/firmware.py test
```

On Windows use `py -3` if `python` is unavailable. `CXX` can select an existing
C++17 compiler as for the other production-state tests. There are no extra
services or dependencies. `tools/mixed_workload.py` compiles the model into a
local temporary directory and runs it without HTTP, sockets, serial or a
physical board. The report has a source commit (when available), tracked
source dirty flag, schema version, exact model assumptions, raw per-request
synthetic stage timestamps, and aggregate/per-command-class statistics.
The ordinary regression also verifies the report's accounting and the
passive collector's privacy and read-only interface.

The model drives the **production** `command_dispatch::State`,
`network_outbox::State`, WS frame encoder and `video_diag::Metrics` on a
single virtual millisecond clock. One 12-second normal input window plus a
1-second drain is repeated for each of two profiles. The occasional profile
has a target change every 1200 ms and one camera-axis change every 300 ms.
The sustained profile uses changing manual targets and both camera axes at
150-ms intervals (the deck's nominal cadence at main `9bbb8a5`). Both use
the existing 350-ms intent renewal, 700-ms range poll, 1-s connectivity probe,
and one ordinary release at the end. Video bookkeeping advances at 10 fps in
both profiles. No real video bytes travel through the model. The fixed
8192-byte frames and 1/2-ms capture/send durations are assumptions, not scene
measurements. The host timestamps are neither CPU benchmarking nor a device
emulator: UART service is byte-count arithmetic at 9600 8N1 with rounded-up
milliseconds and nominal 5-ms dispatcher/network ticks, browser↔ESP transit
is **assumed** 4 ms each way, mock UNO processing takes 2 ms or 4 ms for range,
and render opportunities are at 17-ms intervals. There is no modeled CPU,
Wi-Fi, video bandwidth contention, operating system scheduling, sensor
blocking, or hardware FIFO saturation. Do not infer the effect of video on
real command latency from this model. JSON classification and fixture
payloads match the current supported normal command shape, but this test does
not execute cJSON, ArduinoJson or the real UNO handlers. Reply identity is a
host-only trace index shadowing the fixed outbox; actual repeated `H:"t"`
ACKs cannot establish that identity.

The traces separate these modeled stages (all times in ms):

| Stage | Definitions |
|---|---|
| Request → admission decision | Browser fixture issue time to dispatcher submission; assumed ingress. |
| Admission status wait / RTT | Dispatcher decision to outbox send, and issue to browser receiving the admission status. Not execution or a physical event. |
| Dispatcher queue | Acceptance to writer handoff; actual production priority/coalescing policy, synthetic clock. |
| UART wait and wire transfer | Handoff to modeled first byte, then final byte; calculated by bytes, not a measured UART. |
| UNO queue/service | Request's final byte to modeled service start/finish; assumed service durations. |
| Reply wire and network outbox | Mock reply first/last UART byte, outbox residence, assumed return-network delay, and issue to browser receiving reply. N121 does not send a reply. |
| Browser range rendering opportunity | Range reply receipt to next modeled render interval. The current deck consumes range values in its DOM but does not render generic `{t_ok}` ACKs as completion. |

Every latency distribution reports count, nearest-rank p50/p95/p99 and max.
Missing/unobservable stages are `null` with zero samples; superseded,
rejected, cancelled, expired, or unreplied work is never silently counted as
zero-latency completion. Read the throughput fields together with `counts` and
the production queue high-water/drop/cancellation counters. Throughputs are
normalized by active-window seconds and include drain and boot-wire work where
specified; they are not instantaneous throughput measurements.

### Example output

Offline run on main `9bbb8a5` policies with the fixture above, **model only**:

| Metric | Occasional | Sustained |
|---|---:|---:|
| Offered / written | 100 / 99 | 288 / 277 |
| Dispatcher superseded | 1 | 11 |
| Dispatcher queue high-water | 3 | 4 |
| Network outbox high-water | 3 | 4 |
| Modeled UART request bytes/active s (incl. boot + drain) | 218.3 | 778.3 |
| Dispatcher wait p50/p95/p99 (n) | 1/21/91 ms (99) | 16/61/126 ms (277) |
| Request → admission status p50/p95/p99 (n) | 9/14/14 ms (100) | 9/19/24 ms (288) |
| Request UART wire p50/p95/p99 (n) | 32/52/52 ms (99) | 32/52/52 ms (277) |
| Reply outbox wait p50/p95/p99 (n) | 4/4/14 ms (67) | 4/9/14 ms (255) |
| Request → mock reply p50/p95/p99 (n) | 59/74/134 ms (67) | 74/114/169 ms (255) |
| Range reply render opportunity p50/p95/p99 (n) **from request** | 73/136/136 ms (16) | 140/180/180 ms (16) |

Zero ordinary rejects, expirations, network drops and unaccounted pending
records at drain in these two modeled windows. The longer dispatcher queue
residence under sustained inputs, together with fixed wire-time costs,
explains the model's increase. Assumed UNO/network costs are not measured
bottlenecks. The small range sample means p95 and p99 are effectively maxima;
use longer independently identified actual observations for percentile claims.

For the separately running, real-browser synthetic direct/proxy viewer smoke
check, see `python tools/cockpit_browser_smoke.py --chrome <installed Chromium>`.
This verifies UI and stream integration against the loopback mock; it is not
a hardware latency benchmark. The main host suite covers that UI's ordinary
state transitions without Chromium as well.

## 2. Passive real-session observation (optional, no movement required)

Use the existing authorized cockpit displaying normal video with Diagnostics
open. Keep the current tab visible, and keep the setup stationary for passive
observation. Do **not** create extra operators or generate a scripted hardware
load. Actual physical testing, if separately arranged by the owner, requires
its own appropriate bench setup and must not be inferred from these reports.
This helper never issues commands or changes settings. To record the counters
of an already running session, open that tab's DevTools console and run the
contents of [`tools/observe_workload.js`](../tools/observe_workload.js).
It samples immediately and then three more times with 5-second spacing,
polling the existing `/video-diag` and `/dispatch` routes sequentially with
short timeouts, using that page's admitted SID and authorization. It observes
incoming status/range messages and browser-local range receive→render
opportunities. It does not replace the message handler or intercept/send
control inputs. If the tab is hidden, diagnostics close, the connection is
replaced, or a request fails, collection finishes rather than reconnecting.
The helper prints **only** a JSON report of whitelisted numeric fields and
status counts; no URLs, SIDs, credentials, command arguments, or raw replies.
Save that output locally; the report contains no automatic upload/share.

Before comparing reports, fill in `metadata` (board profile, firmware commit,
build profile, agreed UART rate, direct/proxy transport, scene/resolution and
conditions). State whether it is a hardware or mock session. Never include
credentials, identifying network information, or internal URLs. Do not label
an arbitrary mock's counters as hardware results. Each sample has browser-local
poll times and an ESP-monotonic `sample_us`. The per-interval report computes
counter deltas and rates only when observations are monotonic and present;
incomplete/reset intervals are invalid. The two endpoints are not an atomic
snapshot, and dispatcher rates use approximate browser polling intervals.
Boot-level high-water counts are maxima since boot, not per-window maxima;
network RX/admission counts are current-session fields. Compare same build,
conditions and clock domain. Use the existing [video diagnostic guide](../VIDEO_DIAGNOSTICS.md)
and [network counters](../NETWORK_DELIVERY.md) for precise definitions.

### Evidence available from the current real firmware

| Real stage | What can be observed now | What cannot be inferred |
|---|---|---|
| Browser receive | Count received admission statuses, generic ACKs and range replies. Browser-local range reply→render opportunity distribution. | Request-to-reply latency from reused `H` tags, physical panel scanout or actuator completion. |
| ESP admission | `/dispatch` accepted/busy/invalid/no-intent, high-water, superseded/cancelled/expired/pending; `/video-diag.network` current-session acceptance ages. | Exact per-request send→admit age or accepted→wire distribution. |
| UART | Dispatcher `written` means UART API handoff. Counter deltas, writer waits, calculated byte-time given known byte counts. | When final bytes actually arrive or which repeated ACK belongs to which ticket. |
| UNO | Existing reply presence/type, not matched to an absolute timeline. | Parser/handler CPU time, actual service/queue latency, motion or angle. |
| Network/video | Outbox occupancy, drops, send counts, independent control ages, capture/send/viewer counters. | Shared CPU/radio contention cause from rates alone. |

Unavailable true latency stages are intentionally `null` in the passive
report; **not** filled with synthetic percentiles or guessed from the order
of messages. Meaningful cross-stage hardware latency distributions require
separate explicit correlation and same-clock measurements; there are no new
on-device hooks or wire changes in this PR. Keep this baseline format for
future approved protocol/baud comparisons (#28/#29). No measurements on a
physical robot were collected for #35.
