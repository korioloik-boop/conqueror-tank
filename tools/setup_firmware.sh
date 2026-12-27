#!/usr/bin/env bash
# Requires arduino-cli 1.2.2 (install from official Arduino releases).
set -euo pipefail
cli="${ARDUINO_CLI:-arduino-cli}"
case "${1:-uno}" in
  uno)
    "$cli" core update-index
    "$cli" core install arduino:avr@1.8.6
    "$cli" lib install "FastLED@3.6.0" "IRremote@2.8.0" "Servo@1.2.2"
    ;;
  esp32)
    url=https://espressif.github.io/arduino-esp32/package_esp32_index.json
    "$cli" core update-index --additional-urls "$url"
    "$cli" core install esp32:esp32@3.2.1 --additional-urls "$url"
    ;;
  *) echo "Usage: $0 uno|esp32" >&2; exit 2 ;;
esac
