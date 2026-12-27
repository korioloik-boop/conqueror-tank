#!/usr/bin/env bash
# Compile only: never uploads to a connected device.
set -euo pipefail
cd "$(dirname "$0")/.."
cli="${ARDUINO_CLI:-arduino-cli}"
target="${1:-uno}"
case "$target" in
  uno)
    "$cli" compile --fqbn arduino:avr:uno --build-path "$PWD/build/uno" \
      --build-property 'compiler.cpp.extra_flags=-mcall-prologues' \
      --build-property 'compiler.c.extra_flags=-mcall-prologues' \
      --build-property 'compiler.c.elf.extra_flags=-Wl,--relax' ConquerorCar_Driver_20220311
    ;;
  s3|wrover)
    if [[ "${CI_DUMMY_SECRETS:-0}" == 1 ]]; then
      # Never modify the source sketch or use real credentials in CI.
      mkdir -p build/compile-only/esp32-cam-sta
      find esp32-cam-sta -maxdepth 1 -type f ! -name secrets.h -exec cp {} build/compile-only/esp32-cam-sta/ \;
      cp esp32-cam-sta/secrets.example.h build/compile-only/esp32-cam-sta/secrets.h
      sketch=build/compile-only/esp32-cam-sta
    else
      [[ -f esp32-cam-sta/secrets.h ]] || { echo "Create esp32-cam-sta/secrets.h locally first." >&2; exit 2; }
      sketch=esp32-cam-sta
    fi
    if [[ "$target" == s3 ]]; then
      fqbn='esp32:esp32:esp32s3:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=opi'
    else
      fqbn='esp32:esp32:esp32:FlashSize=4M,PartitionScheme=no_ota,PSRAM=enabled'
    fi
    "$cli" compile --fqbn "$fqbn" --build-path "$PWD/build/$target" "$sketch"
    ;;
  *) echo "Usage: $0 uno|s3|wrover" >&2; exit 2;;
esac
