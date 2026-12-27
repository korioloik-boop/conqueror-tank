"""Compile the same fixed-size acquisition/send accounting used by both ESPs."""
import os
from pathlib import Path
import subprocess


def test_video_metrics(tmp_path):
    exe = tmp_path / ("metrics.exe" if os.name == "nt" else "metrics")
    subprocess.run([os.environ.get("CXX") or "c++", "-std=c++17", "-Wall",
                    "-Wextra", "-Werror", str(Path(__file__).with_name("video_metrics.cpp")),
                    "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def test_real_diagnostic_json(tmp_path):
    import json
    here = Path(__file__).parent
    firmware = here.parent / "esp32-cam-sta"
    stubs = here / "video_diag_host"
    for name in ("esp_http_server.h", "Arduino.h", "WiFi.h", "esp_heap_caps.h",
                 "esp_system.h", "esp_timer.h"):
        (tmp_path / name).write_text('#include "mock_sdk.h"\n', encoding="ascii")
    exe = tmp_path / ("export.exe" if os.name == "nt" else "export")
    subprocess.run([os.environ.get("CXX") or "c++", "-std=c++17", "-Wall", "-Wextra",
                    "-Werror", "-DVIDEO_DIAG_PROFILE=1", "-DVIDEO_DIAG_SERIAL_INTERVAL_MS=5000",
                    "-I", str(tmp_path), "-I", str(stubs), "-I", str(firmware),
                    str(stubs / "harness.cpp"), str(firmware / "video_diag.cpp"), "-o", str(exe)], check=True)
    idle, busy = map(json.loads, subprocess.check_output([str(exe)], text=True).splitlines())
    assert idle["sample_us"] > 2**32 and idle["sta_rssi_dbm"] is None
    assert idle["sent"] == idle["captured"] == idle["stream_stack_min_bytes"] == 0
    assert idle["last_sent_us"] == idle["last_capture_us"] == -1
    assert busy["captured"] == 2 and busy["sent"] == busy["send_fail"] == 1
    assert busy["duplicate"] == busy["lock_miss"] == busy["capture_fail"] == 1
    assert busy["last_seq"] == 33 and busy["last_sent_seq"] == 1
    assert busy["jpeg_bytes"] == 333 and busy["sent_bytes"] == 111
    assert busy["capture"]["sum_us"] == 110 and busy["send"]["sum_us"] == 218
    assert busy["sent_age"]["bins"][0] == 1 and sum(busy["acquired_age"]["bins"]) == 2
    assert busy["internal"]["min_free_bytes"] == 9000 and busy["psram"]["largest_free_bytes"] == 18800
    assert busy["sta_reconnects"] == 1 and busy["sta_rssi_dbm"] == -57
    assert busy["http_stack_min_bytes"] == busy["stream_stack_min_bytes"] == 2345
    assert busy["send_hook_samples"] == busy["capture_hook_samples"] == 1

    assert busy["network"]["rx_age_ms"] == 123 and busy["network"]["accept_age_ms"] == 345
    assert busy["network"]["accepted"] == 2 and busy["network"]["rejected"] == 1
    assert busy["network"]["depth"] == 2 and busy["network"]["high_water"] == 6
    assert busy["network"]["dropped_full"] == 5
