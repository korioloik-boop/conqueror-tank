# Video test coverage

What is executed for the video path, per layer. A successful ESP32 build in CI
only shows that the code compiles; it is not listed as coverage. No test here
accesses a robot. UNO simulator results are separate, see [BUILD.md](../BUILD.md).

| Layer | Test | Runs in CI |
| --- | --- | --- |
| ESP32 handlers on a host | `tests/test_camera_http.py` | every pull request (Windows), manual `full` |
| Python proxy | `tests/test_robustness.py` | every pull request (Windows), manual `full` |
| Browser | `tools/video_browser_test.py`, `tools/cockpit_browser_smoke.py` | manual `full` or `browser-linux` |

## ESP32 handlers

The unmodified `httpd_servers.cpp`, with its session and watchdog state, is
compiled against a simulated camera, clock and network output in
`tests/camera_http_host`. The simulated driver has two buffers, overwrites a
returned one and fails on a leaked, doubly returned or unlocked buffer.

Covered: picture bytes and part format, disconnect and reconnect, a broken
connection in the part header or the picture, failed and repeated captures,
disconnect during a capture, one stream per session, handover to another
operator only after the stream has ended, snapshots, a busy camera, camera
settings, capture and send stall restarts, idle session expiry, camera
initialisation retry, HTTP servers that fail to start or start only partly,
access checks and socket limits.

Not covered in this file:

- WebSocket command input, queued replies and their partial writes
  (`ws_handler` after admission, `ws_send_job`). The queue and session logic
  have their own host tests.
- Access checks for IPv6 peers and for the WebSocket of a LAN client.
- `/health` and `/dispatch` output, and the stock application's session.
- Handlers run one at a time. Calls are interleaved at chosen points, so races
  between real FreeRTOS tasks are not exercised.

## Python proxy

Covered: split, corrupt and oversized parts, session ownership, release and
drain. The browser test adds the proxy's reconnection to the camera after a
connection cut inside a picture.

Not covered: the 6 s read timeout, a viewer too slow for the 2 s write limit,
and saved snapshots.

## Browser

Chromium decodes JPEG pictures of known colours, about 20 KB each at 10 per
second, and the test reads the decoded pixels back. It runs directly against
the simulated ESP32 and again through the proxy.

Covered: parts split across network reads, the rate of decoded pictures,
undecodable pictures, a frozen stream blocking driving after 4 s, a connection
cut inside a picture, reconnection, and release of the stream and picture memory
on disconnect. Limits are generous; this is not a latency measurement.

Not covered: Firefox, Safari and mobile browsers, background tabs and the video
size limits.

## Hardware only

Real camera capture and JPEG quality, Wi-Fi loss and latency, the real HTTP
server and socket behaviour, memory use, and the time a slow viewer keeps the
camera locked ([#7](https://github.com/korioloik-boop/conqueror-tank/issues/7)).
