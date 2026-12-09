#!/usr/bin/env bash
# Build the NumWorks app and install it over USB on the plugged calculator.
# Warning: this replaces the external apps on the calculator.
# The game: E_GAME_PROJECT=projects/<game>/project.json (required for the first
# configure; afterwards the build keeps the game it was configured with).
set -euo pipefail
cd "$(dirname "$0")"

if [[ ! -f "build/numworks/CMakeCache.txt" || -n "${E_GAME_PROJECT:-}" ]]; then
    cmake --preset numworks ${E_GAME_PROJECT:+-DE_GAME_PROJECT="$E_GAME_PROJECT"}
fi
cmake --build --preset numworks
cmake --build --preset numworks-install
