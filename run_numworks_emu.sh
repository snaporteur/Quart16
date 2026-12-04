#!/usr/bin/env bash
# Run the NumWorks app in the N0120 emulator (QEMU), in a window.
#   ./run_numworks_emu.sh          # window
#   ./run_numworks_emu.sh shots    # headless scripted run: report and PNGs in build/numworks-emu/shots/
set -euo pipefail
cd "$(dirname "$0")"

[[ -f build/numworks-emu/CMakeCache.txt ]] || cmake --preset numworks-emu
if [[ "${1:-}" == "shots" ]]; then
    cmake --build --preset numworks-emu-shots
else
    cmake --build --preset numworks-emu-run
fi
