#!/usr/bin/env bash
# Cross-compile the NumWorks app (build/numworks/<name>.nwa and .bin) and print its RAM use.
set -euo pipefail
cd "$(dirname "$0")"

[[ -f build/numworks/CMakeCache.txt ]] || cmake --preset numworks
cmake --build --preset numworks
cmake --build --preset numworks-size
