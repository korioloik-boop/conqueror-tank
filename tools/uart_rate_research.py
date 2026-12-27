#!/usr/bin/env python3
"""Offline UART research: calculate nominal divider rates or summarize captured data.

This tool cannot open a serial port, issue commands, change firmware, or flash a
board. The rates are calculations, not observed measurements.
"""
import argparse
import csv
from fractions import Fraction
import json
from math import ceil, isfinite
from pathlib import Path
import sys


BAUDS = (9600, 19200, 38400, 57600, 76800, 115200, 230400, 250000)
AVR_CLOCK = 16_000_000
ESP_XTAL = 40_000_000
BITS_PER_BYTE = 10  # 8N1
RX_CAPACITY = 63  # one slot of the Arduino AVR 64-byte ring is reserved
FIELDS = (
    "run_id", "evidence", "baud", "scenario", "request_id", "sent_ms",
    "finished_ms", "request_bytes", "reply_bytes", "outcome",
    "uno_rx_peak_bytes", "esp_rx_peak_bytes", "uno_uart_errors_delta",
    "esp_uart_errors_delta",
)
EVIDENCE = {"physical-uart", "physical-host", "simulator", "host", "synthetic"}
OUTCOMES = {"ok", "missing", "invalid"}


def avr_rate(baud):
    # Reproduce ArduinoCore-avr 1.8.6 HardwareSerial::begin's integer arithmetic.
    if baud not in BAUDS:
        raise ValueError(f"Unsupported research rate {baud}")
    u2x = 1
    ubrr = (AVR_CLOCK // 4 // baud - 1) // 2
    if baud == 57600 or ubrr > 4095:
        u2x = 0
        ubrr = (AVR_CLOCK // 8 // baud - 1) // 2
    return u2x, ubrr, Fraction(AVR_CLOCK, (8 if u2x else 16) * (ubrr + 1))


def esp_rate(baud):
    # ESP32-S3 UART_LL, ESP-IDF 858a988d6e, nominal XTAL (Arduino 3.2.1).
    # Integer predivider, then 12-bit integer + 4-bit fractional divider.
    if baud not in BAUDS:
        raise ValueError(f"Unsupported research rate {baud}")
    predivider = ceil(Fraction(ESP_XTAL, 4095 * baud))
    scaled = (ESP_XTAL << 4) // (baud * predivider)
    return predivider, scaled, Fraction(ESP_XTAL << 4, predivider * scaled)


def theoretical_rows():
    for baud in BAUDS:
        u2x, ubrr, avr = avr_rate(baud)
        pre, scaled, esp = esp_rate(baud)
        yield {
            "baud": baud, "avr_u2x": u2x, "avr_ubrr": ubrr,
            "avr_actual": round(float(avr), 2),
            "avr_error_pct": round(float((avr / baud - 1) * 100), 4),
            "esp_predivider": pre, "esp_divider_sixteenths": scaled,
            "esp_actual": round(float(esp), 2),
            "esp_error_pct": round(float((esp / baud - 1) * 100), 4),
            "nominal_bytes_per_second_per_direction": baud // BITS_PER_BYTE,
            "nominal_50_byte_wire_ms": round(50 * BITS_PER_BYTE * 1000 / baud, 3),
            "avr_ring_fill_ms_from_esp": round(float(RX_CAPACITY * BITS_PER_BYTE * 1000 / esp), 3),
            "esp_bytes_in_12ms_ceiling": ceil(esp * Fraction(12, 1000 * BITS_PER_BYTE)),
        }


def _nonnegative_int(value):
    number = int(value)
    if number < 0:
        raise ValueError("negative integer")
    return number


def _optional_int(value):
    return None if value == "" else _nonnegative_int(value)


def _time(value):
    number = float(value)
    if not isfinite(number) or number < 0:
        raise ValueError("time must be finite and nonnegative")
    return number


def read_observations(stream):
    reader = csv.DictReader(stream)
    if tuple(reader.fieldnames or ()) != FIELDS:
        raise ValueError("unexpected CSV header; use UART_RATE_RESEARCH.md template")
    observations = []
    for line, row in enumerate(reader, 2):
        try:
            if None in row or any(v is None for v in row.values()):
                raise ValueError("missing or extra columns")
            if any(not row[name].strip() for name in ("run_id", "scenario", "request_id")):
                raise ValueError("empty run_id, scenario or request_id")
            baud = _nonnegative_int(row["baud"])
            if baud not in BAUDS or row["evidence"] not in EVIDENCE or row["outcome"] not in OUTCOMES:
                raise ValueError("unknown baud, evidence or outcome")
            sent, finish = _time(row["sent_ms"]), _time(row["finished_ms"])
            sent_bytes, reply_bytes = _nonnegative_int(row["request_bytes"]), _nonnegative_int(row["reply_bytes"])
            if sent >= finish or not sent_bytes or (row["outcome"] == "ok" and not reply_bytes):
                raise ValueError("invalid request interval or byte counts")
            optional = {name: _optional_int(row[name]) for name in FIELDS[10:]}
            if optional["uno_rx_peak_bytes"] is not None and optional["uno_rx_peak_bytes"] > RX_CAPACITY:
                raise ValueError("UNO software ring peak exceeds current capacity")
            observations.append({**row, **optional, "baud": baud, "sent_ms": sent,
                                 "finished_ms": finish, "request_bytes": sent_bytes,
                                 "reply_bytes": reply_bytes})
        except (ValueError, TypeError) as exc:
            raise ValueError(f"CSV row {line}: {exc}") from exc
    if not observations:
        raise ValueError("No observations; no physical results yet")
    return observations


def _percentiles(values):
    if not values:
        return None
    sorted_values = sorted(values)
    # Nearest rank, defined for even a one-observation run, without interpolation.
    return {f"p{p}_ms": round(sorted_values[ceil(Fraction(p * len(values), 100)) - 1], 3)
            for p in (50, 95, 99)}


def _complete_stat(rows, field, operation):
    values = [r[field] for r in rows]
    # A missing observation must never be treated as zero errors or empty queue.
    return None if any(v is None for v in values) else operation(values)


def summarize(observations):
    runs = {}
    for row in observations:
        runs.setdefault(row["run_id"], []).append(row)
    results = []
    for run_id, rows in sorted(runs.items()):
        rows.sort(key=lambda r: r["sent_ms"])
        meta = {(r["evidence"], r["baud"], r["scenario"]) for r in rows}
        if len(meta) != 1 or len({r["request_id"] for r in rows}) != len(rows):
            raise ValueError(f"Run {run_id}: mixed metadata or duplicate request_id")
        if any(a["finished_ms"] > b["sent_ms"] for a, b in zip(rows, rows[1:])):
            raise ValueError(f"Run {run_id}: overlapping requests cannot be reliably matched")
        evidence, baud, scenario = meta.pop()
        elapsed = rows[-1]["finished_ms"] - rows[0]["sent_ms"]
        ok = [r["finished_ms"] - r["sent_ms"] for r in rows if r["outcome"] == "ok"]
        missing = sum(r["outcome"] == "missing" for r in rows)
        invalid = sum(r["outcome"] == "invalid" for r in rows)
        req_bytes = sum(r["request_bytes"] for r in rows)
        reply_bytes = sum(r["reply_bytes"] for r in rows)
        results.append({"run_id": run_id, "evidence": evidence, "baud": baud,
                        "scenario": scenario, "requests": len(rows), "ok": len(ok),
                        "missing": missing, "invalid": invalid,
                        "unsuccessful_pct": round(100 * (missing + invalid) / len(rows), 4),
                        "elapsed_ms": round(elapsed, 3), "latency_ok": _percentiles(ok),
                        "request_bytes": req_bytes, "reply_bytes": reply_bytes,
                        "observed_request_Bps": round(req_bytes * 1000 / elapsed, 3),
                        "observed_reply_Bps": round(reply_bytes * 1000 / elapsed, 3),
                        "uno_rx_peak_bytes": _complete_stat(rows, "uno_rx_peak_bytes", max),
                        "esp_rx_peak_bytes": _complete_stat(rows, "esp_rx_peak_bytes", max),
                        "uno_uart_errors": _complete_stat(rows, "uno_uart_errors_delta", sum),
                        "esp_uart_errors": _complete_stat(rows, "esp_uart_errors_delta", sum)})
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    sub.add_parser("rates", help="Print theoretical rates as CSV; no hardware")
    sub.add_parser("template", help="Print a header-only observation CSV")
    report = sub.add_parser("summarize", help="Summarize already captured observations as JSON")
    report.add_argument("csv_file", type=Path)
    args = parser.parse_args()
    if args.action == "rates":
        rows = list(theoretical_rows())
        writer = csv.DictWriter(sys.stdout, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    elif args.action == "template":
        csv.writer(sys.stdout, lineterminator="\n").writerow(FIELDS)
    else:
        try:
            with args.csv_file.open(encoding="utf-8-sig", newline="") as stream:
                results = summarize(read_observations(stream))
        except (OSError, ValueError) as exc:
            parser.error(str(exc))
        print(json.dumps(results, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
