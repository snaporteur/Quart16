#!/usr/bin/env bash
# Build the desktop preset and play the game in a raylib window.
#   E_GAME_PROJECT=projects/<game>/project.json ./run_game.sh   # configure for that game
#   ./run_game.sh                                  # the game the build was configured with,
#                                                  # TinyCity the first time
#   ./run_game.sh --frames 60 --screenshot out.png # arguments go to the game
# The one shortcut with a default game: TinyCity, the example, so that the engine can be shown
# at once. It passes it to CMake like any other: CMake itself never picks a game.
set -euo pipefail
cd "$(dirname "$0")"

cached="$(sed -n 's/^E_GAME_PROJECT:[A-Z]*=//p' build/desktop/CMakeCache.txt 2>/dev/null || true)"
if [[ -z "$cached" || -n "${E_GAME_PROJECT:-}" ]]; then
    cmake --preset desktop -DE_GAME_PROJECT="${E_GAME_PROJECT:-projects/TinyCity/project.json}"
fi
cmake --build --preset desktop

# The executable is named after the game ("name" of its project.json), like CMake does;
# the game is the one in the build's cache.
project="$(sed -n 's/^E_GAME_PROJECT:[A-Z]*=//p' build/desktop/CMakeCache.txt)"
[[ "$project" == /* ]] || project="$PWD/$project"
name="$(sed -n 's/^  "name": *"\([^"]*\)".*/\1/p' "$project" | head -n 1)"
exec "./build/desktop/${name:-quart16}" "$@"
