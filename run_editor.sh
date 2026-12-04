#!/usr/bin/env bash
# Build and open the tinyengine editor on a game.
#   ./run_editor.sh                               # the first projects/<game>/project.json
#   ./run_editor.sh projects/<game>/project.json
set -euo pipefail
cd "$(dirname "$0")"

project="${1:-${E_GAME_PROJECT:-$(ls projects/*/project.json 2>/dev/null | sort | head -n 1)}}"
if [[ -z "$project" ]]; then
    echo "no project: pass a project.json" >&2
    exit 1
fi
exec cargo run --manifest-path workflow/Cargo.toml -p tinyengine-editor -- "$project"
