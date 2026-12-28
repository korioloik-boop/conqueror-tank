#!/usr/bin/env bash
# Real AVR CPU simulation against the production sketch ELF, no flashing.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ $# -gt 0 ]]; then elf="$1"; else elf="$(python3 tools/firmware.py elf uno)"; fi
[[ -f "$elf" ]] || { echo "Build UNO first with tools/build_firmware.sh uno"; exit 2; }
mkdir -p build/tests
cc -std=c99 -O2 -c esp32-cam-sta/uart_link_bp.c -o build/tests/uart_link_bp.o
c++ -std=c++17 -O2 -c tests/simavr_link.cpp -o build/tests/simavr_link.o
# Debian/Ubuntu install: libsimavr-dev libsimavrparts1 simavr build-essential.
# Paths may be overridden for a locally extracted package.
cc -std=c99 -O2 -I"${SIMAVR_INCLUDE:-/usr/include}" -I"${SIMAVR_INCLUDE:-/usr/include}/simavr" \
   tests/simavr_uno.c build/tests/simavr_link.o build/tests/uart_link_bp.o -L"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" \
   -Wl,-rpath,"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" -lsimavrparts -lsimavr -lstdc++ -lm -o build/tests/simavr_uno
timeout 45s build/tests/simavr_uno "$elf"
