#!/usr/bin/env bash
# Build the desktop preset and play the game in a raylib window.
#   ./run_game.sh                                  # the game of projects/ (or E_GAME_PROJECT)
#   ./run_game.sh --frames 60 --screenshot out.png # arguments go to the game
# E_GAME_PROJECT=projects/<game>/project.json picks another game.
set -euo pipefail
cd "$(dirname "$0")"

if [[ ! -f build/desktop/CMakeCache.txt || -n "${E_GAME_PROJECT:-}" ]]; then
    cmake --preset desktop ${E_GAME_PROJECT:+-DE_GAME_PROJECT="$E_GAME_PROJECT"}
fi
cmake --build --preset desktop

# The executable is named after the game ("name" of its project.json), like CMake does.
project="${E_GAME_PROJECT:-$(ls projects/*/project.json 2>/dev/null | sort | head -n 1)}"
project="${project:-tests/assets/project.json}"
name="$(sed -n 's/^  "name": *"\([^"]*\)".*/\1/p' "$project" | head -n 1)"
exec "./build/desktop/${name:-tinyengine}" "$@"
