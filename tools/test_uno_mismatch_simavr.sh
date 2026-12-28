#!/usr/bin/env bash
# UNO and ESP32 firmware of different ages on one UART. With --former, the ELF
# is a UNO build from before the binary protocol. No upload.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ $# -gt 0 ]]; then elf="$1"; shift; else elf="$(python3 tools/firmware.py elf uno)"; fi
[[ -f "$elf" ]] || { echo "Build UNO first with make build TARGET=uno"; exit 2; }
mkdir -p build/tests
cc -std=c99 -O2 -c esp32-cam-sta/uart_link_bp.c -o build/tests/uart_link_bp.o
c++ -std=c++17 -O2 -c tests/simavr_link.cpp -o build/tests/simavr_link.o
cc -std=c99 -O2 -Wall -Wextra -I"${SIMAVR_INCLUDE:-/usr/include}" -I"${SIMAVR_INCLUDE:-/usr/include}/simavr" \
   tests/simavr_mismatch.c build/tests/simavr_link.o build/tests/uart_link_bp.o -L"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" \
   -Wl,-rpath,"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" -lsimavrparts -lsimavr -lstdc++ -lm -o build/tests/simavr_mismatch
timeout 45s build/tests/simavr_mismatch "$elf" "$@"
