# Bounded control-network delivery

This stage retains the exclusive cockpit session, existing UART protocol, UNO
behavior, video pipeline and independent pilot deadlines. It removes ordinary
outbound socket work from the UART reader/control loop.

- The UART reader publishes each complete reply to a fixed-size generation-
  tagged outbox and immediately continues. Four ordinary telemetry slots keep
  the newest records (evict the oldest on full). Eight separate status slots
  preserve command admission/rejection notices without allowing sensor traffic
  to displace them. A status overflow fails closed: the owner is retired rather
  than silently losing a rejection. No per-message network allocation or USB
  print is needed on the UART reader path; optional periodic diagnostic logs
  remain unchanged.
- A separate 4 KiB-stack network worker owns legacy TCP accepts, reads,
  heartbeat and writes, and schedules **at most one** ordinary WS delivery job
  at any time. It never waits for UART TX capacity. The Arduino loop still
  services UART receive. The dedicated UART dispatch task (#32) retains its
  independent TX/STOP/lease policy and publications never perform network work
  while holding its lock. Generation tags survive a close/reopen, including
  an already scheduled old job. Closing the owner clears pending records. A UART brace message also remembers the generation at its opening byte; a partial blob crossing a session change is discarded. The unchanged UART protocol does not identify a delayed reply that begins entirely after a new session opens.
- WS delivery runs on the socket-owning HTTPD task to avoid concurrent socket
  writers and FD-reuse races: one complete, unmasked text frame, one
  `send(..., MSG_DONTWAIT)`. The worker posts the job; command intake does not
  post or wait for it. No waits for peer buffer availability are permitted.
  A zero-byte would-block result drops ordinary telemetry; partial or fatal
  writes close the socket (its frame boundary cannot safely be recovered).
  Status writes fail closed on would-block. The WS send override also avoids
  blocking automatic protocol replies after the upgrade. A socket's own
  admission handshake remains an HTTPD operation, not a queued command.
- Legacy port 100 remains password-protected-hotspot-only and mutually
  exclusive. Its existing brace framing and heartbeat behavior are retained,
  but ordinary replies use the bounded outbox and nonblocking sends. A failed
  heartbeat or partial frame releases the legacy session. The old application
  is not a second operator or spectator. This is a compatibility transport;
  the browser/proxy is the preferred operator interface.
- The six-second control-text idle timer in the fixed session gate is checked
  independently of the sender by the Arduino loop. HTTP and MJPEG progress do
  not refresh it. The network worker schedules the generation-checked actual
  WS shutdown. Existing ESP/UNO movement leases and STOP behavior are
  unchanged. No long socket operation holds the dispatcher mutex.

## Diagnostics

The existing authenticated `/video-diag` response now has a `network` object.
The cockpit video status remains separate; its diagnostics **Control link**
reports **Control live/stale/down** from actual received control-text
age, not image freshness. Expanded detail reports local acceptance separately.
No extra endpoint, periodic request or public credential is introduced.

| Fields | Meaning |
| --- | --- |
| `rx_age_ms`, `accept_age_ms`, `reject_age_ms` | Milliseconds since a syntactically valid control text frame/legacy blob, local command admission, or local rejection in the currently admitted session; -1 if not observed. |
| `rx`, `accepted`, `rejected` | Current-session text/command counts. Text includes connectivity heartbeat; admission counts exclude that heartbeat. Admission means the ESP command intake accepted the request, **not** physical actuation or a delivered acknowledgement. |
| `depth`, `high_water`, `enqueued`, `sent` | Current queue occupancy (excludes one in-flight frame), boot-lifetime high water and queued-message enqueue/complete-network-send counts. Maximum queue occupancy 12 records. Direct handshake, automatic WS control frames and legacy heartbeat sends are not included in the queue counts. |
| `dropped_full`, `dropped_closed`, `would_block` | Boot-lifetime ordinary eviction, stale/closing-session discard, and zero-byte ordinary send backpressure drops. |
| `failed`, `status_full`, `post_fail` | Boot-lifetime unrecoverable queued-frame writes, status overflow requiring closure, and failed HTTPD work posts. A failed post does not consume another job slot. |
| `worker_stack_min_bytes` | Network worker unused-stack high-water mark, sampled every five seconds outside the queue lock. Zero until the first sample. |

Queue and liveness state is fixed-size. The worker stack is a new bounded
runtime allocation, not part of the Arduino linker static-RAM total. The
ordinary/latest policy intentionally favors recent measurements over retaining
every old reply. A slow peer cannot hold the ordinary command path waiting for
a telemetry frame to drain. This is a software scheduling property, not a
claim that all network syscalls are constant-time or that MCU/RTOS latency
has been measured. Receiving an incomplete WS request, camera/network
framebuffer separation, global socket budgeting/recovery and the UART
codec are separate issues (#10, #7, #28). The dispatcher (#32) remains independent.

## Verification

Run the standard `python tools/firmware.py test`. New production-state
tests cover bounded FIFO/latest eviction, status priority and capacity,
cross-generation scheduled-job retirement, independent receive/acceptance
ages, and complete WS frame encoding. The real diagnostic exporter is
also tested using an SDK I/O double, and the cockpit's JS regression
distinguishes control liveness from live video. Existing normal single-user
proxy/loopback and browser tests remain. Use the optional
`tools/cockpit_browser_smoke.py` for real Chromium on synthetic local streams.
No physical controller, robot, Wi-Fi measurements or hardware fault
injection were used; physical latency, real socket behavior under load and
stack high-water on the user's boards remain to be measured.
