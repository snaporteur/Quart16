#!/usr/bin/env bash
# Build the Casio Graph 90+E add-in (<name>.g3a at the repository root); needs the fxSDK.
#   ./build_casio.sh          # the game
#   ./build_casio.sh bench    # TinyBench.g3a
# The game: E_GAME_PROJECT=projects/<game>/project.json (required for the first
# configure; afterwards the build keeps the game it was configured with).
set -euo pipefail
cd "$(dirname "$0")"

preset=casio
[[ "${1:-}" == "bench" ]] && preset=casio-bench
if [[ ! -f "build/$preset/CMakeCache.txt" || -n "${E_GAME_PROJECT:-}" ]]; then
    cmake --preset "$preset" ${E_GAME_PROJECT:+-DE_GAME_PROJECT="$E_GAME_PROJECT"}
fi
cmake --build --preset "$preset"
