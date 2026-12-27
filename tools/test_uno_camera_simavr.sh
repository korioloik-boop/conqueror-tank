#!/usr/bin/env bash
# Camera-only integration test against real UNO ELF (simulated GPIO, no upload).
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ $# -gt 0 ]]; then elf="$1"; else elf="$(python3 tools/firmware.py elf uno)"; fi
[[ -f "$elf" ]] || { echo "Build UNO first with make build TARGET=uno"; exit 2; }
mkdir -p build/tests
cc -std=c99 -O2 -I"${SIMAVR_INCLUDE:-/usr/include}" -I"${SIMAVR_INCLUDE:-/usr/include}/simavr" \
   tests/simavr_camera.c -L"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" \
   -Wl,-rpath,"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" -lsimavrparts -lsimavr -o build/tests/simavr_camera
timeout 45s build/tests/simavr_camera "$elf"
