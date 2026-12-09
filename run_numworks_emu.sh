#!/usr/bin/env bash
# Run the NumWorks app in the N0120 emulator (QEMU), in a window.
#   ./run_numworks_emu.sh          # window
#   ./run_numworks_emu.sh shots    # headless scripted run: report and PNGs in build/numworks-emu/shots/
# The game: E_GAME_PROJECT=projects/<game>/project.json (required for the first
# configure; afterwards the build keeps the game it was configured with).
set -euo pipefail
cd "$(dirname "$0")"

if [[ ! -f "build/numworks-emu/CMakeCache.txt" || -n "${E_GAME_PROJECT:-}" ]]; then
    cmake --preset numworks-emu ${E_GAME_PROJECT:+-DE_GAME_PROJECT="$E_GAME_PROJECT"}
fi
if [[ "${1:-}" == "shots" ]]; then
    cmake --build --preset numworks-emu-shots
else
    cmake --build --preset numworks-emu-run
fi
