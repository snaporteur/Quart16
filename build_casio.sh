#!/usr/bin/env bash
# Build the Casio Graph 90+E add-in (<name>.g3a at the repository root); needs the fxSDK.
#   ./build_casio.sh          # the game
#   ./build_casio.sh bench    # TinyBench.g3a
set -euo pipefail
cd "$(dirname "$0")"

preset=casio
[[ "${1:-}" == "bench" ]] && preset=casio-bench
[[ -f "build/$preset/CMakeCache.txt" ]] || cmake --preset "$preset"
cmake --build --preset "$preset"
