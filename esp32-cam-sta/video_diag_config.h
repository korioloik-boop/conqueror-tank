#pragma once
// Set to e.g. 5000 for one compact diagnostic Serial line per 5 seconds.
// HTTP and viewer diagnostics don't require serial logging. No per-frame logs.
#ifndef VIDEO_DIAG_SERIAL_INTERVAL_MS
#define VIDEO_DIAG_SERIAL_INTERVAL_MS 0
#endif
#if VIDEO_DIAG_SERIAL_INTERVAL_MS != 0 && VIDEO_DIAG_SERIAL_INTERVAL_MS < 1000
#error "Choose 0 (off) or an interval of at least 1000 ms"
#endif

// Set to 1 in an instrumented build to time bookkeeping on actual hardware.
// Disabled by default; enabling measures one acquisition and send per 32 frames.
#ifndef VIDEO_DIAG_PROFILE
#define VIDEO_DIAG_PROFILE 0
#endif
