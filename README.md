# tinyengine

An ultra-light 3D game engine in C99 for graphing calculators, with a demo game: a small open
city with a third-person camera, pedestrians, traffic and drivable cars.

The engine draws 320×222 frames without a framebuffer, in fixed point only, from game data
that stays in flash, and keeps its RAM in one static heap (140 KB on the NumWorks, 200 KB on
the Casio).

## What it does

- **Rendering:** six horizontal bands with a 16-bit depth buffer, flat, perspective-textured
  and horizontal-plane fills, distance fog, per-chunk visibility sets, levels of detail down
  to sprite impostors, limbed characters, a 2D layer for text.
- **World:** a grid of 2 m cells with sloped terrain, objects that add their own collisions
  (walls, bridges, ceilings), zones with properties, interiors as separate scenes, a road
  graph.
- **Gameplay modules,** optional and driven by `const` structs of the game: actors, vehicles,
  walking and driving AI with its spawner, follow and free cameras, cutscenes with subtitles.
- **Assets:** JSON, PGM and PNG source files compiled by a Rust program into C arrays, as part
  of the build.

## Targets

| Target | CPU | Engine heap | Front-end |
|---|---|---|---|
| Casio Graph 90+E / fx-CG50 | SH4A, about 117 MHz by default, no FPU | 200 KB | `main_casio.c` (fxSDK, gint) |
| NumWorks N0120 | Cortex-M7, 550 MHz at most | 140 KB | `main_numworks.c` (EADK, nwlink) |
| Desktop | any | 140 KB, like the NumWorks | `main.c` (raylib), for development and tests |

The NumWorks build also runs on this repository's own N0120 emulator (QEMU) and as a host
program with UBSan.

## Quick start (desktop)

You need CMake 3.20 or later, Ninja, a C compiler, the Rust toolchain (the asset compiler is
built with `cargo`, which downloads its crates the first time) and raylib. On macOS:
`brew install cmake ninja raylib`, and Rust from <https://rustup.rs>.

```bash
cmake --preset desktop
cmake --build --preset desktop     # asset compiler, assets, engine, game, tests
ctest --preset desktop
./build/desktop/tinyengine
```

| Action | Calculator button | Desktop key (US layout) |
|---|---|---|
| Walk, turn / drive, steer | arrows | arrows |
| Run | A | Z |
| Jump | B | X |
| Fire (hold) | X | A |
| Enter or leave a car, take a door | Y | S |
| Weapon menu | SELECT | Backspace |
| Menu: move, press, cancel | arrows, A, B | arrows, Z, X |
| Orbit the camera | L / R | Q / W |
| Debug free camera | START | Enter |
| Cutscene: go on / skip | A / SELECT | Z / Backspace |
| Quit | | Escape |

The calculator keys are listed in [platform/casio/README.md](platform/casio/README.md) and
[platform/numworks/README.md](platform/numworks/README.md).

## Calculators

```bash
cmake --preset numworks && cmake --build --preset numworks       # tinyengine.nwa and .bin
cmake --preset numworks-emu && cmake --build --preset numworks-emu-run   # N0120 emulator
cmake --preset casio && cmake --build --preset casio             # TinyEngine.g3a
```

Every preset, its requirements and its outputs are in [docs/build.md](docs/build.md).

## Repository layout

```
src/engine/     The engine: e_engine.h (public API), e_assets.h (data format),
                core/ render/ world/ play/
src/game/       The demo game (g_*): its types and tuning, controls, weapons, HUD, doors
assets/         Source assets: projects, scenes, objects, cutscenes, textures, font
main*.c         One front-end per platform
platform/       Platform code, the NumWorks emulator and host build, platform READMEs
workflow/       Host tools (a Cargo workspace): compiler/, test_assets_gen/
cmake/          Build modules and toolchain files
tests/          Host unit tests and benchmarks
docs/           Documentation
```

Generated files (`data.c`, `data.h`) are written inside the build directory and are never
committed.

## Documentation

| Document | Content |
|---|---|
| [docs/architecture.md](docs/architecture.md) | Layers, the frame from input to pixels, the engine/game boundary, building another game |
| [docs/rendering.md](docs/rendering.md) | The rendering pipeline, its data, limits and performance rules |
| [docs/world.md](docs/world.md) | Grid, chunks, terrain, volumes, collisions, raycast, zones, roads |
| [docs/gameplay.md](docs/gameplay.md) | Actors, vehicles, AI, cameras, cutscenes, a minimal game, the demo game |
| [docs/logic.md](docs/logic.md) | Entities, loadgroups, gamestates |
| [docs/memory.md](docs/memory.md) | Heap, arenas, pools, static RAM, flash, budgets and how to check them |
| [docs/build.md](docs/build.md) | Requirements, every build command, assets, VS Code, compiling efficiently |
| [docs/formats.md](docs/formats.md) | The source formats: project, scene, object, cutscene, text |
| [docs/guide.md](docs/guide.md) | Where to change what |
| [docs/devices.md](docs/devices.md) | Calculators: setup, hardware checklist, measured figures |
| [docs/bench/README.md](docs/bench/README.md) | Saved Casio benchmark reports |
| [workflow/test_assets_gen/README.md](workflow/test_assets_gen/README.md) | The generator of the demo's textures and terrain grids |
| [roadmap.md](roadmap.md) | What is ahead, open limits and known issues |

[CLAUDE.md](CLAUDE.md) holds the conventions and the working rules of the project.
