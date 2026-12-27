#!/usr/bin/env bash
# Compatibility entry point; tools/firmware.json defines all profile settings.
set -euo pipefail
case "${1:-uno}" in
  esp32) target=s3 ;;
  *) target="${1:-uno}" ;;
esac
exec python3 "$(dirname "$0")/firmware.py" setup "$target"
