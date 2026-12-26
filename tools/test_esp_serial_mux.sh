#!/usr/bin/env bash
# Actual ESP serial_mux.cpp, host platform fakes; not an ESP CPU simulation.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/tests
flags=()
if [[ "${SANITIZE:-1}" == 1 ]]; then
    flags=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
c++ -std=c++17 -Wall -Wextra -Werror -O2 "${flags[@]}" \
    -DCONFIG_IDF_TARGET_ESP32S3 -Itests/esp_host_stubs -Iesp32-cam-sta \
    -I"${CJSON_INCLUDE:-/usr/include/cjson}" tests/esp_serial_mux.cpp esp32-cam-sta/serial_mux.cpp \
    "${CJSON_LIB:--lcjson}" -o build/tests/esp_serial_mux
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}" UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}" build/tests/esp_serial_mux
