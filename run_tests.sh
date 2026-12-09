#!/usr/bin/env bash
# Build the desktop preset and run every C test, then the Rust tests.
#   ./run_tests.sh            # ctest (desktop) + cargo test
#   ./run_tests.sh strict     # another test preset: desktop-debug, strict, numworks-host
# The game: E_GAME_PROJECT=projects/<game>/project.json (required for the first
# configure; afterwards the build keeps the game it was configured with).
set -euo pipefail
cd "$(dirname "$0")"

preset="${1:-desktop}"
if [[ ! -f "build/$preset/CMakeCache.txt" || -n "${E_GAME_PROJECT:-}" ]]; then
    cmake --preset "$preset" ${E_GAME_PROJECT:+-DE_GAME_PROJECT="$E_GAME_PROJECT"}
fi
cmake --build --preset "$preset"
ctest --preset "$preset"
cargo test --manifest-path workflow/Cargo.toml --workspace
