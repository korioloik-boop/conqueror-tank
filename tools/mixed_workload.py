#!/usr/bin/env python3
"""Reproducible, offline normal-workload diagnostic using production queue policies.

This never opens sockets, reads configuration credentials, or contacts a board.
All times are simulated milliseconds, except the optional saved-observation input
which is explicitly labeled as browser/device counter observations by the collector.
"""
import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# Percentiles are nearest-rank (not an interpolated claim of precision).
STAGES = {
    "request_to_admission_decision": ("issued", "admitted"),
    "admission_status_outbox_wait": ("admitted", "status_sent"),
    "request_to_admission_status": ("issued", "status_received"),
    "dispatcher_queue_wait": ("admitted", "handoff"),
    "uart_tx_wait_after_handoff": ("handoff", "uart_start"),
    "uart_request_wire": ("uart_start", "uno_received"),
    "uno_processing_queue_wait": ("uno_received", "uno_start"),
    "uno_processing_assumed": ("uno_start", "uno_done"),
    "uart_reply_wait": ("uno_done", "reply_start"),
    "uart_reply_wire": ("reply_start", "reply_received"),
    "reply_outbox_wait": ("reply_received", "reply_sent"),
    "reply_return_network_assumed": ("reply_sent", "browser_reply"),
    "request_to_browser_reply": ("issued", "browser_reply"),
    "range_reply_to_render_opportunity": ("browser_reply", "ui_range"),
    "request_to_range_render_opportunity": ("issued", "ui_range"),
}
ASSUMPTIONS = {
    "clock_ms": 1,
    "uart_baud_8n1": 9600,
    "dispatcher_tick_ms": 5,
    "network_worker_tick_ms": 5,
    "browser_to_esp_ms": 4,
    "esp_to_browser_ms": 4,
    "uno_service_other_ms": 2,
    "uno_service_range_ms": 4,
    "browser_render_interval_ms": 17,
    "video_fps": 10,
    "synthetic_jpeg_bytes": 8192,
    "video_capture_ms": 1,
    "video_send_ms": 2,
    "active_window_ms": 12000,
    "drain_window_ms": 1000,
    "description": "Production dispatcher, outbox, frame encoder and video counters; normal virtual byte service. No hardware simulation, actual radio, RTOS, UNO execution, video/data contention, or display. Correlation is a host-only trace index, not a feature of the existing wire protocol.",
}


def percentile_summary(values):
    values = sorted(values)
    if not values:
        return {"samples": 0, "p50": None, "p95": None, "p99": None, "max": None}
    return {"samples": len(values), **{f"p{p}": values[math.ceil(p * len(values) / 100) - 1]
                                     for p in (50, 95, 99)}, "max": values[-1]}


def stage_summary(rows):
    result = {}
    for name, (start, end) in STAGES.items():
        samples = []
        for row in rows:
            a, b = row[start], row[end]
            if a < 0 or b < 0:
                continue
            if b < a:
                raise ValueError(f"Negative modeled interval: {name}")
            samples.append(b - a)
        result[name] = percentile_summary(samples)
    return result


def summarize(model):
    rows = model["records"]
    kinds = sorted({row["kind"] for row in rows})
    d, net, video = model["dispatcher"], model["network"], model["video"]
    if d["accepted"] != d["written"] + d["superseded"] + d["cancelled"] + d["expired"] + d["pending"]:
        raise ValueError("Unbalanced dispatcher accounting")
    if d["written"] != sum(row["handoff"] >= 0 for row in rows):
        raise ValueError("Trace does not match dispatcher handoffs")
    if d["accepted"] != sum(row["admission"] == "accepted" for row in rows):
        raise ValueError("Trace does not match admission count")
    count_statuses = sum(row["status_received"] >= 0 for row in rows)
    if count_statuses != len(rows):
        raise ValueError("Missing modeled admission decision")
    seconds = model["active_ms"] / 1000
    model["counts"] = {
        "offered": len(rows), "admission_status_received": count_statuses,
        "reply_expected_after_handoff": sum(row["handoff"] >= 0 and row["reply_bytes"] > 0 for row in rows),
        "reply_received": sum(row["browser_reply"] >= 0 for row in rows),
        "range_render_opportunities": sum(row["ui_range"] >= 0 for row in rows),
        "not_handed_off": sum(row["handoff"] < 0 for row in rows),
    }
    model["throughput_per_active_second_including_drain"] = {
        "offered_commands": len(rows) / seconds,
        "written_commands": d["written"] / seconds,
        "uart_tx_bytes_including_boot_stop": model["wire_bytes"] / seconds,
        "uart_reply_bytes_including_boot_stop": model["reply_bytes"] / seconds,
        "ws_outbox_records": net["sent"] / seconds,
        "video_frames": video["sent"] / seconds,
        "video_bytes": video["sent_bytes"] / seconds,
    }
    model["latency_ms"] = stage_summary(rows)
    model["by_kind"] = {kind: {"offered": len(items), "latency_ms": stage_summary(items)}
                        for kind in kinds if (items := [r for r in rows if r["kind"] == kind])}
    # Conservation counters and sample denominators explicitly keep superseded,
    # rejected, or unreplied work out of observed latency distributions.
    return model


def generate():
    with tempfile.TemporaryDirectory(prefix="mixed-workload-") as temp:
        exe = Path(temp) / ("mixed.exe" if os.name == "nt" else "mixed")
        compiler = os.environ.get("CXX") or "c++"
        subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "tests/mixed_workload.cpp", "-o", str(exe)], cwd=ROOT, check=True)
        models = json.loads(subprocess.check_output([str(exe)], timeout=15, text=True))
    return {"schema_version": 1, "classification": "synthetic_normal_workload_model_only",
            "time_unit": "ms", "percentile_method": "nearest_rank",
            "assumptions": ASSUMPTIONS, "profiles": [summarize(m) for m in models]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, help="write full JSON report to this local path")
    args = parser.parse_args()
    result = generate()
    # Git is optional for downloaded source archives. No host paths or IDs are included.
    try:
        result["source_commit"] = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT,
                                                          text=True, stderr=subprocess.DEVNULL).strip()
        result["tracked_source_dirty"] = bool(subprocess.check_output(
            ["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT, text=True))
    except (OSError, subprocess.SubprocessError):
        result["source_commit"] = None
        result["tracked_source_dirty"] = None
    text = json.dumps(result, indent=2, allow_nan=False) + "\n"
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text, encoding="utf-8")
        for profile in result["profiles"]:
            d = profile["dispatcher"]
            q = profile["latency_ms"]["dispatcher_queue_wait"]
            end = profile["latency_ms"]["request_to_range_render_opportunity"]
            print(f"MODEL {profile['profile']}: offered={profile['counts']['offered']} "
                  f"written={d['written']} superseded={d['superseded']} high_water={d['high_water']}; "
                  f"dispatcher p50/p95/p99 {q['p50']}/{q['p95']}/{q['p99']}ms (n={q['samples']}); "
                  f"range render opportunity p95 {end['p95']}ms (n={end['samples']})")
        print(f"Synthetic-only JSON report saved: {args.output}")
    else:
        print(text, end="")


if __name__ == "__main__":
    main()
