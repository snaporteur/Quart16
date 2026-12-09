#!/usr/bin/env bash
# Build and open the Quart16 editor on a game.
#   ./run_editor.sh
set -euo pipefail
cd "$(dirname "$0")"

exec cargo run --manifest-path workflow/Cargo.toml -p quart16-editor --release
