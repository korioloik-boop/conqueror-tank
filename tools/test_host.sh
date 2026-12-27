#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/tests
python3 -m pytest -q
c++ -std=c++11 -Wall -Wextra -Werror tests/leases.cpp -o build/tests/leases
build/tests/leases
node tests/deck_state.js
