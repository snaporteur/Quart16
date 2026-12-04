#!/usr/bin/env bash
# Build the NumWorks app and install it over USB on the plugged calculator.
# Warning: this replaces the external apps on the calculator.
set -euo pipefail
cd "$(dirname "$0")"

[[ -f build/numworks/CMakeCache.txt ]] || cmake --preset numworks
cmake --build --preset numworks
cmake --build --preset numworks-install
