# Single active operator

There is no spectator mode or automatic takeover. Load the cockpit through the
private hotspot, the existing LAN token URL, or the optional host proxy. The
first authenticated WebSocket admitted owns the live cockpit. A second tab
(including one with the same login cookie), device, CLI, or connection through
the other route sees **SESSION BUSY**. It does not start video, poll live
diagnostics, change settings, or send commands. Close it or leave it waiting.
Use **Disconnect** in the active cockpit (or close that tab), then **Retry
session** in the other one. A refused page never retries in the background. If a socket closes before explicit admission (for example a full server before the busy status arrives), the page shows session unavailable and likewise needs an explicit Retry/Connect.

An operator still has concurrent independent connections: one command WS,
one MJPEG stream, and short authenticated HTTP requests for live snapshots,
camera settings, `/health` and `/video-diag`. Loading the page itself does not
reserve the robot. The browser generates a new 128-bit random SID for each
document, not a shared cookie or persistent device identifier; every live
request carries the SID. The actual existing access authentication remains
the private hotspot association, LAN token, or the host's gated access.
A SID correlates connections, not identities, and is not an alternative to
authentication. Treat access tokens and current session IDs as private; the
plaintext direct HTTP/WS transport remains suitable only for a trusted network.

An owner can reconnect after unexpected link loss. Commands are never queued
for later replay; video must be fresh before driving, old held inputs are
cleared, and a gamepad must neutralize. A second page attempting during
shutdown may also see busy: retry once cleanup has finished. Focus/visibility
loss still stops movement; a hidden page does not automatically retry its WS.
The document can retain the session while it is still connected; disconnect
explicitly to make ownership available immediately. Independent video/HTTP
requests have no authority without the admitted WS. The ESP marks the session
draining on WS close or six seconds without WS text activity; video or HTTP
traffic cannot renew that deadline. The old stream and in-flight HTTP handlers
must drain and serial close/STOP cleanup finish before another owner is accepted.
An already-requested absolute camera target is not a measured angle. Manual
N123 direction has its own short lease and explicit neutral; global STOP or
admitted-session close cancels both manual streams. The existing motor lease,
JSON transport, baud rate and UNO watchdogs remain; N123 is an additional
command with no automatic replay. Emergency STOP is always available to the admitted operator;
a refused connection cannot interrupt a valid owner. This is not a new
physical safety guarantee or hardware timing measurement.

## Host proxy and administration

`tank_proxy.py` remains useful for a local same-origin path, HTTPS through
Tailscale, snapshot storage, and browser secure-context features. It no longer
fans out video or WebSocket data. It forwards the same random SID to the ESP
with the device token server-side, keeps the single bounded latest-frame
buffer, and retains the pilot timeout. It has no second upstream or downstream
operator and does not reopen a lost upstream WS behind a live browser:
the browser establishes a fresh connection, without replay. The LAN front
door still authenticates using its existing HttpOnly cookie; the session gate
is separate from that access grant. The existing Wi-Fi setup/recovery page
remains independently authenticated, even with no live cockpit session.
Changing Wi-Fi settings may intentionally disconnect a session. Saved snapshot
galleries are still available through the existing access gate; they are not
live camera feeds.

The original AP-only raw TCP command connection on port 100 is a mutually
exclusive alternative transport. It cannot coexist with an admitted cockpit
and cannot establish a browser session. Its command framing/heartbeat contract
remains unchanged, but old application live-video requests with no SID are
not part of the cockpit protocol. Use the paired web cockpit for video and
diagnostics. The updated CLI also claims an exclusive SID and waits for
admission before sending commands or requesting a live snapshot. Use the
matching new ESP32 firmware, embedded UI, optional proxy scripts and CLI.
Old clients without a SID are not compatible with live cockpit access.

## Verification

Run the standard `python tools/firmware.py test`. The production fixed-size C++
session state is compiled with a host clock/mutex; regressions cover admission,
same-ID duplicate prevention, concurrent independent requests, close/drain,
legacy exclusion, and stale generation protection. Loopback proxy tests check
device/front-door/direct coexistence, ordinary release and explicit retry,
read-only ownership, and pilot renewal. The embedded JS test rejects a busy
page without opening video/issuing commands.
Optional `python tools/cockpit_browser_smoke.py --chrome PATH` exercises two
real Chromium tabs through the actual proxy and a synthetic loopback robot,
as well as the direct cockpit, with no physical hardware or controller.
The existing bounded video reader and UART/PWM behavior have not been retuned
here. Socket budgeting, video pipeline optimization and deeper network queue
work are separate tasks. Actual ESP32 session/close timing and operation over
the owner's Wi-Fi and Bluetooth hardware remain unverified.
