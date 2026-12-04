#!/usr/bin/env bash
# Build the desktop preset and run every C test, then the Rust tests.
#   ./run_tests.sh            # ctest (desktop) + cargo test
#   ./run_tests.sh strict     # another test preset: desktop-debug, strict, numworks-host
set -euo pipefail
cd "$(dirname "$0")"

preset="${1:-desktop}"
[[ -f "build/$preset/CMakeCache.txt" ]] || cmake --preset "$preset"
cmake --build --preset "$preset"
ctest --preset "$preset"
cargo test --manifest-path workflow/Cargo.toml --workspace
