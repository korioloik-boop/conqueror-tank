# Where is the frame rate dropping?

The camera, TCP sender, MJPEG reader and browser renderer need not run at the same rate. Measure the same interval on both sides. No control commands, resolution changes, extra video connection or serial monitor are required.

1. Open the deck normally and click **Diagnostics**, or append `&diag=1` (or `?diag=1` if there is no query). Keep that tab visible. The panel separates capture, send, receive and display opportunities/s and reports memory and link state. Expand its detail for cumulative counts and latency buckets. It works on the camera page or through the authenticated deck proxy.
2. Live diagnostics require the admitted cockpit session, like the video.
   To inspect raw counters, use the active cockpit tab's developer console
   (same-origin camera or authenticated proxy). Its `diagUrl` is the current
   session's read-only endpoint; don't print or share it since direct mode may
   include the private access token.
3. Compute each device rate: `1e6 * (new_count - old_count) / (new.sample_us - old.sample_us)`, using `captured` and `sent` separately. Use the same delta for JPEG bytes/s. Discard intervals across restart; do not compare different devices or a hidden browser tab. Example in the active cockpit console:

   ```js
   const sample = async () => {
     const r = await fetch(diagUrl, {cache: 'no-store'});
     if (!r.ok) throw Error('diagnostics unavailable: HTTP ' + r.status);
     return r.json();
   };
   const a = await sample();
   await new Promise(resolve => setTimeout(resolve, 5000));
   const b = await sample(), dt = (b.sample_us - a.sample_us) / 1e6;
   if (dt <= 0 || b.captured < a.captured || b.sent < a.sent) throw Error('new boot: sample again');
   console.table({capture_fps:(b.captured-a.captured)/dt, sent_fps:(b.sent-a.sent)/dt,
                  jpeg_kB_s:(b.sent_bytes-a.sent_bytes)/dt/1000});
   ```

**Reading a discrepancy.** Low capture rate and long capture calls suggest the acquisition path; long send calls suggest back-pressure and can also depress capture rate because one loop does both. Send successes without matching receiver progress indicate that bytes haven't reached that viewer yet (or that the proxy latest-frame buffer dropped frames). High receive rate but rising busy drops/low display rate points at the viewer. None of these proves a root cause alone.

## What is counted?

Device counters accumulate since boot, across stream reconnects. `sample_us`, `last_capture_us` and `last_sent_us` use the ESP's monotonic microsecond clock; the latter two start at -1. Camera counters are **stream-handler** progress, not the physical sensor's free-running FPS, still snapshots or a count of all driver-level drops.

| Fields | Meaning |
|---|---|
| `captured`, `last_seq`, `jpeg_bytes` | New non-null, nonduplicate buffers acquired for streaming; last 32-bit stream sequence (also in the device MJPEG header); cumulative bytes in these JPEGs. |
| `sent`, `last_sent_seq`, `sent_bytes` | Only frames for which the multipart header **and entire JPEG** were accepted by the HTTP send routine; not a TCP ACK, decode or proof of display. Partial failed writes contribute no successful frames/bytes. |
| `capture_fail`, `duplicate`, `lock_miss`, `send_fail` | Null buffers, repeated timestamps rejected, unsuccessful camera-mutex attempts (not necessarily lost frames), and failed sends respectively. Idle time with no viewer does not increment a drop count. |
| `capture`, `send` | Each has `sum_us`, `last_us`, `max_us`. Capture is time in fb_get for accepted buffers, not mutex wait; send is elapsed time writing header and payload on both successful and failed attempts. Window means: Δsum/Δcaptured and Δsum/(Δsent+Δsend_fail), only when denominator >0. |
| `acquired_age`, `sent_age` | From the driver's first-DMA-buffer timestamp to acquisition or successful send completion, using only the ESP clock. Six cumulative bins: ≤16, (16,33], (33,67], (67,125], (125,250], >250 ms; unusable stamps go to `unknown`. Subtract histograms for a window. |
| `internal`, `psram` | Separate 8-bit-capable regions, each with `free_bytes`, `min_free_bytes` (sum of region low-water marks) and `largest_free_bytes`. A falling largest block with stable free space can indicate fragmentation; a low minimum by itself isn't evidence of a leak. |
| `http_stack_min_bytes`, `stream_stack_min_bytes` | ESP-IDF stack high-water marks: smallest unused stack in bytes for the current web server task, and the most recently sampled stream task. Stream is sampled on sequences 1, 257, …; zero until first sample. |
| `sta_rssi_dbm`, `sta_associations`, `sta_reconnects`, `reset_reason` | Router/STA RSSI (null without a connection, not hotspot client RSSI), all STA association events, count after the first association (including intentional reconnects after changing router settings), and the numeric ESP-IDF esp_reset_reason_t code. No signal-history sampling in the frame loop. |

Viewer counters reset on page reload and are collected only while the diagnostics panel is open. RX counts complete multipart payloads delivered to that tab, including busy drops and invalid JPEG markers. **Last picture** is the camera's `X-Frame-Sequence` of the newest part received, shown beside the device's `last_sent_seq` from its latest poll; the two are sampled at different moments, so compare their progress, not one difference. **Lost before viewer** counts gaps in these numbers within one browser video connection: mostly pictures replaced in the proxy's one-slot latest-frame buffer, plus any cut off when the proxy reopened the camera. It stays separate from busy drops, which did reach the tab. Decode errors are failed image loads; decoded is successful image loads. **Display*** counts at most one successfully loaded image per visible requestAnimationFrame opportunity; multiple decodes before one callback coalesce. It is an estimate, not proof of panel scanout. The viewer's age histogram is **receive→render opportunity on the same browser clock**, with the same six bins. Don't subtract browser times from ESP times. The optional single-operator proxy buffer has no counters of its own; its drops appear as lost before viewer.

The `network` JSON object reports independent control text/admission ages and bounded outbound queue/drop/worker-stack counters; see [field definitions](NETWORK_DELIVERY.md).

## Cost and optional diagnostics

Both supported builds use fixed-size counters, no frame copies or heap allocation for bookkeeping, and a short lock for updates and snapshots. No per-frame logging or periodic requests with the panel closed. The open panel polls sequentially at about two-second intervals; heap queries run on demand. Use 2–5 s samples, not a tight poll.

- In `esp32-cam-sta/video_diag_config.h`, set **VIDEO_DIAG_SERIAL_INTERVAL_MS** to e.g. 5000 for one compact Serial line per five seconds at 115200 baud. Zero (default) disables it. The interval field is boot milliseconds and wraps; counts are cumulative. `missed` in this log is capture_fail + duplicate, not lock retries. Full detail is in JSON.
- Set **VIDEO_DIAG_PROFILE** to 1 (default 0) in a diagnostic build. It times acquisition/send **bookkeeping**, sampling roughly one frame in 32. The sampling phase rotates to include occasional stack probes. Compare delta `capture_hook.sum_us` / delta `capture_hook_samples` and the send equivalents, then compare their sum to a frame period (e.g. 50,000 µs at 20 fps). These hooks include clock-read/lock costs but exclude reporting, network I/O and some timestamp reads. Defer performance claims until measurement on your hardware, with the same scene/settings, client and Wi-Fi, comparing default vs diagnostic builds.
- Host arithmetic benchmark: `c++ -std=c++17 -O2 tests/video_metrics.cpp -o metrics-bench`, then `./metrics-bench --bench`. One Linux x86-64 / GCC 14 run: **7.7 ns/frame** for synthetic bookkeeping; accumulator **248 B**. This does **not** time ESP locks, Wi-Fi, camera, or real FPS.
- MJPEG parser benchmark: `node tests/mjpeg_parser_bench.js` compares the deck's reader with the one it replaced on identical bytes. One Linux x86-64 / Node 22 run with 60 KB pictures: **230 → 17 µs/frame** in 1460-byte pieces, 56 → 8 µs in 8 KB pieces and 27 → 10 µs in 64 KB pieces. This is desktop CPU time spent splitting and copying only, not decoding, display or camera FPS.
- Run the regression suite using `python tools/firmware.py test`. It covers late timestamps, failed sends, JSON and memory partitions, truncated HTTP responses and browser errors/drops/coalescing. A synthetic 10 fps MJPEG stream in headless Chrome yielded 20 parts received, 20 decoded and 20 rendering opportunities (0 busy / 0 decode errors); this tests the viewer, not a camera.

Initial compile-only footprint (Arduino CLI 1.2.2, esp32:esp32 3.2.1, old dummy settings vs main 1579f90, before Wi-Fi provisioning and watchdog updates):

| Target | Program bytes (base → instrumented) | Static RAM bytes (base → instrumented) |
|---|---:|---:|
| ESP32-S3 | 1,051,362 → 1,055,918 (+4,556) | 53,648 → 53,936 (+288) |
| ESP32-WROVER | 1,087,450 → 1,091,998 (+4,548) | 53,896 → 54,168 (+272) |

An extra S3 build with both profiling and five-second serial reporting enabled compiled at 1,056,502 program / 53,992 static RAM bytes. Static RAM is not peak heap or CPU time. No physical board measurements were made here.

After incorporating Wi-Fi provisioning and watchdog changes at main e0ef818,
the new compile-only recipe generates valid test-only settings (exercising the
real authorization code). S3 measured 1,087,002 → 1,091,650 program bytes
(+4,648), and 54,760 → 55,024 static RAM bytes (+264). The earlier WROVER
measurement in the table applies to the earlier base only; consult the
current build's CI logs for absolute sizes. Measurements are compile-only,
not on-device latency, throughput or heap evolution.
