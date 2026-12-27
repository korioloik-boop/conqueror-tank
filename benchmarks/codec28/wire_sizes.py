#!/usr/bin/env python3
"""Offline byte count and theoretical 8N1 wire time; no UART/dispatch."""
import csv
import json
import sys

# Shape-size accounting only. Binary payload sizes are from the abstract schema
# plus representative response accounting; none is a chosen wire contract.
samples = [
    ("header, explicit tag", {"H":"t","N":100}, 2, 2),
    ("header, default tag (internal)", {"N":100}, 2, 2),
    ("scalar", {"H":"d","N":21,"D1":2}, 3, 3),
    ("two numeric fields", {"H":"t","N":5,"D1":1,"D2":180}, 5, 5),
    ("four fields, two narrow", {"H":"t","N":120,"D1":255,"D2":1,"D3":255,"D4":1}, 5, 6),
    ("four fields and 32-bit time", {"H":"t","N":7,"D1":0,"D2":255,"D3":255,"D4":255,"T":2000}, 10, 10),
    ("numeric response", "{d_150}", 3, 3),
    ("tagged acknowledgement (estimate)", "{t_ok}", 1, 1),
    ("tagged boolean (estimate)", "{t_true}", 2, 2),
]
# 1 type/version byte, 1 length, 2 CRC bytes, 1 COBS code byte, 1 delimiter.
# Each count here is short enough that COBS's encoded-size bound adds one byte.
overhead = 6
writer=csv.writer(sys.stdout,lineterminator="\n")
writer.writerow("shape,json_or_legacy_B,bitproto_framed_B,fixed_framed_B,json_9600_ms,bp_9600_ms,fixed_9600_ms,json_38400_ms,bp_38400_ms,fixed_38400_ms".split(","))
for name, txt, bp, fixed in samples:
    text=txt if isinstance(txt,str) else json.dumps(txt,separators=(",",":"))
    sizes=(len(text.encode("ascii")),bp+overhead,fixed+overhead)
    times=[10000*size/baud for baud in (9600,38400) for size in sizes]
    writer.writerow([name,*sizes,*(f"{x:.3f}" for x in times)])
