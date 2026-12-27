#!/usr/bin/env bash
# Compatibility entry point; compile only.
set -euo pipefail
args=()
if [[ "${CI_DUMMY_SECRETS:-0}" == 1 ]]; then args+=(--dummy); fi
exec python3 "$(dirname "$0")/firmware.py" build "${1:-uno}" "${args[@]}"
