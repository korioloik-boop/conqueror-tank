#!/usr/bin/env bash
# Real production ELF on simulated ATmega328P; samples AVR SRAM and allocator.
set -euo pipefail
cd "$(dirname "$0")/.."
elf="${1:-build/uno/ConquerorCar_Driver_20220311.ino.elf}"
[[ -f "$elf" ]] || { echo 'Build UNO first with tools/build_firmware.sh uno'; exit 2; }
mkdir -p build/tests
cc -std=c99 -O2 -Wall -Wextra -Werror -I"${SIMAVR_INCLUDE:-/usr/include}" \
   -I"${SIMAVR_INCLUDE:-/usr/include}/simavr" tests/uno_regression.c \
   -L"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" \
   -Wl,-rpath,"${SIMAVR_LIB:-/usr/lib/x86_64-linux-gnu}" -lsimavrparts -lsimavr -o build/tests/uno_regression
runner=build/tests/uno_regression
timeout 180s "$runner" "$elf" contract | tee build/tests/uno-contract.log
timeout 60s "$runner" "$elf" oom | tee build/tests/uno-oom.log
timeout 60s "$runner" "$elf" deep 2 | tee build/tests/uno-deep-safe.log
# The legacy JSON depth risk is isolated to a fresh process. Only this known
# crash shape is XFAIL; other failures and hangs remain errors. A future fix
# may pass; a larger-depth run is still useful as an informative diagnostic.
if timeout 120s "$runner" "$elf" deep 20 >build/tests/uno-deep.log 2>&1; then
    cat build/tests/uno-deep.log
    echo 'XPASS nested JSON diagnostic: all 20 levels completed; update the known risk'
else
    rc=$?
    cat build/tests/uno-deep.log
    [[ "$rc" == 1 ]] && grep -q '^DEEP-BEGIN depth=' build/tests/uno-deep.log && \
      grep -q '^CPU stopped: 7,' build/tests/uno-deep.log && ! grep -q '^FAIL' build/tests/uno-deep.log || exit 1
    echo 'XFAIL known nested JSON CPU crash (isolated process; inspect depth and SP)'
fi
for ((i=1; i<=${STRESS_REPEATS:-2}; i++)); do
    timeout 300s "$runner" "$elf" stress "${STRESS_BATCH:-160}" "${STRESS_ROUNDS:-4}" | tee "build/tests/uno-stress-$i.log"
done
