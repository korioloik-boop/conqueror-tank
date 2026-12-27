#!/usr/bin/env bash
# Passive ordinary sensor sampling of the compiled production ELF, no upload.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ $# -gt 0 ]]; then elf="$1"; shift; else elf="$(python3 tools/firmware.py elf uno)"; fi
[[ -f "$elf" ]] || { echo "Build UNO first with make build TARGET=uno"; exit 2; }
mkdir -p build/tests
cc -std=c99 -O2 -Wall -Wextra -I"${SIMAVR_INCLUDE:-/usr/include}" -I"${SIMAVR_INCLUDE:-/usr/include}/simavr" \
   tests/simavr_peripheral.c -L"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" \
   -Wl,-rpath,"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" -lsimavrparts -lsimavr -o build/tests/simavr_peripheral
timeout 45s build/tests/simavr_peripheral "$elf" "$@"
