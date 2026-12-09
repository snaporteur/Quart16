# Quart16

Ultra-light 3D game engine in C99 for calculators, with a basic GTA III–like open world on top:
- a third-person camera;
- an orthogonal city with a short draw distance;
- pedestrians, traffic and drivable cars.

**Before searching the code, read [docs/guide.md](docs/guide.md)**: it maps every goal
("tune the cars", "add a prefab", "change the controls"…) to the exact file and symbol. Each
header opens with a comment describing its module.

| Read | For |
|---|---|
| [docs/architecture.md](docs/architecture.md) | layers, the frame, the engine/game boundary, building another game |
| [docs/rendering.md](docs/rendering.md), [docs/world.md](docs/world.md), [docs/gameplay.md](docs/gameplay.md) | how each part works, its limits |
| [docs/logic.md](docs/logic.md) | entities, loadgroups, gamestates |
| [docs/ui.md](docs/ui.md) | panels: menus, overlays, the title and the HUD |
| [docs/memory.md](docs/memory.md) | RAM, heap, flash, measured figures |
| [docs/build.md](docs/build.md) | every build command, assets, VS Code, compiling efficiently |
| [docs/formats.md](docs/formats.md) | asset source formats (code comments cite its section numbers) |
| [docs/devices.md](docs/devices.md) | calculators, hardware checklist, measured figures |
| [docs/editor.md](docs/editor.md) | the editor's specification, plan and state |
| [roadmap.md](roadmap.md) | what is ahead, known issues |

## Status (keep this section current)

- **Done:** the engine (renderer, world, gameplay modules, text, cutscenes, scenes), the asset
  compiler and its source formats (version 1, scenes 5, project 4; materials and profiles in files; pools of objects, the weapons one of them; assets version 22), entities with
  messages, loadgroups and gamestates, the user interface (panels: menus and overlays, `src/engine/ui`), the base game TinyCity (its title, intro and flow are gamestates; `projects/TinyCity/` keeps one car, one pedestrian, the pistol and the police, the other examples are in `tests/assets/`) on the engine's
  modules, the AI (traffic and walk files, threats, paths, routes, orders, attacks), items to take
  (`item_pickup`), doors (`func_door`, `func_door_rotating`), the demo's police and wanted level
  (`g_police`), trucks and buses (vehicles up to 5 probes long), triggers for the player on foot,
  driving, or driving one spawner's car, and a round `marker` object, saving and loading (the logic
  and the player: `e_save.h`, `g_save.c`; desktop, NumWorks host and Casio files, the NumWorks
  storage), the source formats read and written, the editor (milestones M0 to M9, dockable windows, the Traffic and Walk tools, the panels), one CMake build for every target, the NumWorks emulator, the VS Code
  configuration. No audio. Object attachments are not implemented.
- **Verified 2026-12-02:** 34/34 tests (presets `desktop`, `strict`, `numworks-host` with UBSan), 276
  Rust tests (compiler 57 + 1 + 47, formats 24, generator 17, editor 130; the 2 that build and play the game are ignored: they need a display);
  clippy and fmt clean; `bench_city` hashes `f8f7154f` (drive), `a33569fc` (random), unchanged;
  NumWorks `.text` 121 696, `.rodata` 339 774, `.data` 0, `.bss` 143 872, 5 208 B free of 149 080
  (148 B more than at the base of the branch, measured 143 724: 144 B of weapons, 4 B of saving);
  N0120 emulator 43.3 fps on the scripted run (title, city, weapon menu) (43.7 at the base of the
  branch on the same machine); `Quart16.g3a` 553 752 B (547 556 at the base); engine heap of the
  demo on the host: persistent 56 280 B (unchanged), frame peak 73 216 B (`bench_city`); a save is
  1 496 B on the small test map, 1 460 B on the test city. Far view figures of 2026-12-01: 38.4 fps
  on the emulator's scripted run, frame peak 79 816 B. Doors on the host: `e_logic_update` 0.57 us,
  0.94 us with three doors moving.
- **Verified 2026-12-03 (10-part characters):** TinyCity's player, pedestrians and officers have
  elbows and knees (10 parts); `desktop`, `strict`, `numworks-host` 33/33, the Rust tests pass;
  NumWorks `.bss` unchanged (5 208 B free); N0120 emulator 44.7 fps on the scripted run.
- **Verified 2026-12-04 (NumWorks save as a Python script):** the save is `<game>_save.py`,
  `print("Save file for <game>")` and a JWT (HS256) in comments (`platform/common/save_text.h`);
  `nw_storage.c` rewritten after Epsilon's sources (the bytes after the records are not cleared,
  the new record writes the size 0 that ends them, Epsilon's record cache cleared when records
  move, its offsets checked with the ARM compiler); `desktop`, `strict`, `numworks-host` 35/35
  (`test_save_text`, `test_nw_storage` added, `test_police` disabled); the host build saves
  `tinycity_save.py` (2 184 B), "Continuer" shows, one changed character hides it; NumWorks
  `.bss` unchanged (5 208 B free), `.text` 124 172.
- **Verified 2026-12-05 (texts written in parameters, subtitles while driving):** a `text`
  parameter is written in place (`"@name"`: a text of the project), cut like a subtitle and added
  after the project's texts; `ui_panel`'s `Show` takes one, which the panel's `{@}` writes
  ([ui](docs/ui.md#subtitles-while-the-game-goes-on)); assets version 22, save format 2 (a save is
  64 B longer: 1 524 B on the test city); `desktop`, `strict`, `numworks-host` 35/35; NumWorks `.bss`
  unchanged (5 208 B free), `.text` 124 492. Not tried by hand in the game or the editor.
- **Verified 2026-12-06 (water, drowning, 1 024 traffic nodes):** scene flag `8` makes water
  cells (`E_CELL_WATER`); an actor on foot standing in water drowns (`e_actor_drown`,
  `E_PLAY_ACTOR_DIED` carries the cause), a vehicle that reaches it sinks (`E_VEHICLE_SUNK`) and
  its driver drowns; the editor's texture tool paints water; traffic files take 1 024 nodes and
  2 048 roads, the compiler refuses a route table over 2 MiB; `desktop`, `strict`, `numworks-host`
  35/35, 278 Rust tests (compiler 58 + 1 + 48), clippy and fmt clean, `bench_city` hashes
  unchanged; NumWorks `.bss` unchanged (5 208 B free), `.text`
  124 732. Not tried by hand in the game or the editor; water is drawn with its material only.
- **Verified 2026-12-09 (renamed Quart16):** the engine is Quart16 everywhere (crates `quart16-*`,
  CMake targets `quart16_*`, options `QUART16_*`, modules `cmake/Quart16*.cmake`); source files say
  `"format": "quart16.<kind>"` and the old `tinyengine.<kind>` is refused; the save key changed
  (`quart16 save <game>`), so older saves are refused; `desktop`, `strict`, `numworks-host` 35/35,
  278 Rust tests, clippy and fmt clean, test assets unchanged by the generator; NumWorks `.bss`
  unchanged; the Casio add-in builds. The GitHub repository is `snaporteur/Quart16`; the local
  folder keeps the name `tinyengine` (the owner, 2026-12-09).
- **Verified 2026-12-09 (the game is always given):** CMake builds only `E_GAME_PROJECT`, which
  is required (no game guessed from `projects/` or the tests); the scripts take it from the
  environment, `run_game.sh` alone defaults to TinyCity; `desktop`, `strict`, `numworks-host` 35/35.
- **Verified 2026-12-09 (the macOS menu bar):** on macOS the editor's menus are in the system's
  menu bar (`muda`, a macOS-only dependency; `editor/src/menu_bar.rs`), the window keeps a bar
  with the Run buttons; other systems unchanged (the same menus, now drawn from
  `ui/menu.rs`); 131 editor tests, clippy and fmt clean; the editor starts. Not tried by hand
  (the menus, the shortcuts, Cmd+C/V in text fields); not compiled for Windows or Linux.
- **Verified 2026-12-09 (scene origin, camera speed, editor speed, set height):** a scene may say
  `"origin": "center"`: the positions of its files go from minus half the map to plus half, the
  loader (`quart16-formats`) moves them to the corner, so the engine and the compiled data are
  unchanged; the editor draws and edits such a scene around (0, 0) (`map::origin`), a scene
  property toggles it; the camera view has a speed button (1 to 500 m/s); `desktop` 35/35, 282
  Rust tests (formats 25, editor 133), clippy and fmt clean, test assets unchanged by the
  generator; a centred GVV `main` gives the same game frame as before. Editor on big maps: the
  dependencies are optimised in the dev profile, the terrain is drawn in blocks of 4 x 4 chunks
  culled per view (camera draw distance 50 to 2 000 m, 500 at first), the mouse tests the
  nearest chunks first; on GVV's 624 x 416 map (dev Mac, screenshot mode) a frame takes 3.9 ms in
  the dev build `run_editor.sh` runs (64 ms before), 3.7 ms in release (6), a terrain pick 15 us
  (2.9 ms, same answer). The displacement tool has a "Set height" mode (a typed y, hard edge);
  editor tests 134. Not tried by hand.
- **Verified on the calculator 2026-12-02:** leaving the NumWorks app with Home (N0120, Epsilon
  26.4.0) no longer crashes: the app clears its RAM, then lets the kernel end it in
  `eadk_event_get` ([devices](docs/devices.md#leaving-with-home)).
- **Disabled:** the CTest test `test_police` (`tests/CMakeLists.txt`), while the owner aligns the
  heat values of `g_police.c`; it is still built.
- **Not verified:** saving on either calculator (the NumWorks storage code and the Casio file have
  never run: [devices](docs/devices.md#saving-on-the-calculators-never-run)), saving and the new weapon
  menu by hand in the desktop window; the police, the items, the doors, the trucks and buses on a calculator and
  by hand in the desktop window (only the tests and the emulator's scripted run, which has none of
  them on screen); measurements of the current build on either calculator (testers run the current builds
  regularly on their calculators; last Casio measurement 24.0 fps at 191 MHz, 14.4 at 117 MHz,
  2026-11-28); the VS Code files in the editor; the Quart16 editor on Windows and
  Linux, and most of M7 to M9, the Traffic and Walk tools, the pools, the profiles and the panels by hand; the cost of a `dim` background on the Casio; the cost of the AI and of a second sun (`relight`) on a
  calculator; cars on bridges; the far view on either calculator; the 2 Rust tests that play the game
  with the far view compiled (they need a display: they build it, and the window cannot open).
- **Next:** [roadmap.md](roadmap.md).

## Targets and hard constraints

| Target | CPU | Notes |
|---|---|---|
| Casio Graph 90+E | SH4A, ~117 MHz (191 overclocked), **no FPU** | Reference CPU for every performance budget. Engine heap 200 KB |
| NumWorks N0120 | Cortex-M7 (STM32H725), 550 MHz max | The owner's model. Reference for the RAM budget. Engine heap 140 KB |
| Desktop | any | raylib front-end, for development and tests only (heap 140 KB, same as NumWorks) |

- Render at **320×222**, aim for **~24 fps on the Casio**.
- **≤ 200 KB of RAM** for the engine core: everything in `src/`, the game, and the engine heap.
  Platform SDK buffers (the Casio VRAM, raylib) do not count.
- **NumWorks hard limit:** Epsilon 22.2.8 gives external apps **149 080 B**
  (0x240129A8–0x24037000) for `.data + .bss`; the stack is the OS's. The `numworks` build links
  the `.bin` against that range, so an overflow fails the build. About 5 KB are free: check
  `cmake --build --preset numworks-size` after adding any static.
- Game content lives in flash as `static const` data and is read in place. The flash budget
  is **5 MB** (the owner's limit, `budget.flash_kb` 5120 in `projects/TinyCity/project.json`); the
  demo takes ~250 KB.

## Layout

```
src/engine/     e_engine.h (public API), e_assets.h (data contract), core/, render/, world/,
                logic/ (entities, gamestates; knows no gameplay module),
                ui/ (panels, on logic/),
                play/ (actors, vehicles, AI, cameras, cutscenes; entry e_play.h)
src/game/       The demo game: game.c, g_defs, g_weapon, g_hud, g_cutscene, g_police
main*.c         Front-ends: main.c (raylib), main_numworks.c, main_casio.c
platform/       common/, casio/ (platform code, TinyBench), numworks/ (emu/, sim/)
projects/       The games, one folder each: TinyCity, the example, is tracked here; other games
                are git repositories of their own, ignored by this repository
                (`projects/TinyCity/`: the base game). In a game, in any folder: project.json, classes.json, gamestates/, scenes/, objects/, cutscenes/,
                materials/, profiles/, ui/, textures/, fonts/
workflow/       Host tools, one Cargo workspace: compiler/, formats/ (source files), test_assets_gen/,
                editor/ (never part of the game build)
cmake/          Build modules and toolchain files
tests/          assets/ (a frozen copy of the demo's and the map `bends`, the only ones tests use), host unit tests (e_test.h, test_*.c, game_unity.h) and benchmarks
docs/           Documentation; docs/bench/ Casio reports
```

`data.c` / `data.h` are generated into `build/<preset>/generated/`: never write or commit them.

## Conventions you must know

- **AI is for the engine** (the owner, 2026-12-02): the engine, its tools and docs are written
  mostly by AI; the assets of games (models, textures, maps, stories, texts) are made by people.
  Do not author a game's content unless the owner asks for it.
- **Games live in `projects/`** (the owner, 2026-12-02): one folder per game. TinyCity is the
  example shipped with the engine and tracked here; any other game is its own git repository,
  ignored by this repository. The build takes only `E_GAME_PROJECT`, which is required: no
  game is ever guessed from `projects/` or the tests (the owner, 2026-12-09).
- **Generic features belong in the engine** (the owner, 2026-11-28): what another game would
  reuse goes in `src/engine/` behind an `e_` API, driven by data or `const` structs where
  possible; `src/game/` holds this demo game's policy (weapons stay in the game). Moving
  existing game code into the engine needs the owner's go.
- **Asset generation tools** (the owner): a tool that generates asset files is allowed, but it
  is not part of the compiler. It goes in its own crate (`workflow/test_assets_gen`), is run by
  hand and is never run by the build.
- **CMake is the only build system**, and the build compiles the assets.
- **Units:** `e_fx` 16.16 fixed point in metres; `e_angle` 65536 = one turn, counter-clockwise
  seen from above, 0 = north = −Z.
- **Axes:** right-handed, Y up, X east, Z south (scene array column = X, row = Z). Faces are
  CCW.
- **One `project.json` per game**; the sun, the default spawn and the gamestates of the
  start belong to the scene. C code takes its objects from roles (`DATA_OBJECT_<ROLE>`), not names; a
  role that is a pool (`DATA_POOL_<ROLE>`) has several, each with a profile (`profiles/` of the game).
- **Where the AI goes** is in files of the scene, never in material names:
  `<scene>.scene.traffic.bin` (nodes and roads) and `.walk.pgm` (pavements, crossings).
- **World** ([docs/world.md](docs/world.md)): 2 m cells, 0.25 m heights, 16×16-cell chunks,
  3×3 active window; collisions use the grid and the objects' volumes, never meshes; outside
  the map is a wall.
- **Gameplay** ([docs/gameplay.md](docs/gameplay.md)): actors and vehicles driven by
  `e_intent`, addressed by pool index (never keep pointers across frames), modules started from
  `g_init`; the one play listener must not spawn or remove.
- **Logic** ([docs/logic.md](docs/logic.md)): the engine stays generic (open worlds of any kind): no
  word for mission or story in `src/engine/`, and `src/engine/logic/` includes no gameplay header
  (CTest `logic_knows_no_gameplay`).
- **User interface** ([docs/ui.md](docs/ui.md)): a panel is a menu or an overlay; panels and buttons are
  entities (`ui/title`, `ui/title/play`). **The flow of the game goes in gamestates, not in C** (the
  owner, 2026-12-01): C keeps what is critical and offers inputs, outputs and `ui_values`. Respawn is still C. The player
  starts without weapons: `item_pickup` entities under its spawn give them.
- **Controls** (desktop keys): arrows, A [Z] run, B [X] jump, X [A] fire, Y [S] use,
  SELECT [Backspace] weapon menu, L/R [Q/W] orbit, START [Enter] debug camera. In menus: arrows, A press, B cancel.
- `e_assets.h` is the contract with `workflow/compiler`: change both together and bump
  `E_ASSETS_VERSION` and the compiler's `ASSETS_VERSION`.
- `data.h` names every asset (`DATA_PREFAB_<NAME>`, in alphabetical order: never hard-code an
  index).
- The project starts in `title`; what starts in another scene (`E_GAME_START`, tests, TinyBench) has no
  title and no intro.

## Engine rules (`src/`)

- **C99**, no compiler extensions except behind macros in `e_types.h` (`E_INLINE`, `E_HOT`,
  `E_CLZ32`, `E_FAIL`…).
- **No `float`/`double`.** All maths is fixed point, because the Casio has no FPU. Floats are
  allowed only in host code: `main.c`, `workflow/`, the NumWorks emulator and host build, and
  `tests/`. The CTest check `no_float_in_src` enforces it on `src/` and the generated data.
- **No undefined behaviour:**
  - never left-shift a negative value; multiply by `E_FX_ONE` instead;
  - the `numworks-host` build runs UBSan and aborts on any UB, so run its tests and
    `numworks-host-shots` after touching maths.
- **No `malloc`/`free`.** All memory comes from the engine heap (`e_memory.h`): a persistent
  arena, a per-frame arena reset every frame, and fixed-size pools. The game keeps its own
  state in static variables.
- **No libc beyond** `<stdint.h>`, `<stddef.h>` and `<string.h>` (`memcpy`/`memset`).
- **No I/O** in the engine:
  - the platform passes input and time in;
  - it receives pixels through the `present` callback, one horizontal band at a time
    (or gives the band's memory with `e_render_to`);
  - never assume a full framebuffer.
- **Hot loops:**
  - no division per pixel;
  - no branches that can be hoisted out of the loop;
  - textures with power-of-two sizes, addressed with masks.
- Every size limit is a constant in `core/e_config.h`, and every budget is checked with
  `E_STATIC_ASSERT` or at runtime in debug builds.

## Naming

- **Engine:**
  - public symbols use the `e_` prefix in snake_case (`e_world_height_at`);
  - types: `e_vec3`, `e_mesh`;
  - macros and constants: `E_` (`E_BAND_H`).
- **Game:** the `g_` prefix, and `G_` for constants.
  - File-local functions are `static` and carry their module prefix (`g_wpn_`, `g_hud_`,
    `g_cut_`; plain `g_` in game.c), because the tests compile every game module as one
    translation unit.
  - Small hot helpers are `static E_INLINE` in headers.
- Includes are flat: header names are unique across `src/`.

## Commands

Update this section and [docs/build.md](docs/build.md) when the build changes.

```bash
cmake --preset desktop -DE_GAME_PROJECT=projects/TinyCity/project.json   # required the first time
cmake --preset desktop && cmake --build --preset desktop && ctest --preset desktop
./build/desktop/TinyCity                        # [--frames 60 --screenshot out.png] [--save PATH]
cmake --preset strict && cmake --build --preset strict && ctest --preset strict
cmake --preset numworks-host && cmake --build --preset numworks-host && ctest --preset numworks-host
cmake --build build/desktop --target bench_city bench_city_prof bench_raster
./build/desktop/bench_city                      # frame hashes and host times
cmake --build --preset asset-report             # data budgets
cargo test --manifest-path workflow/Cargo.toml --workspace
cargo clippy --manifest-path workflow/Cargo.toml --workspace --all-targets -- -D warnings
cargo fmt --manifest-path workflow/Cargo.toml --all --check
cargo run --manifest-path workflow/Cargo.toml -p quart16-editor -- projects/TinyCity/project.json
cargo run --manifest-path workflow/Cargo.toml -p quart16-test-assets-gen -- --check tests/assets
cmake --preset numworks && cmake --build --preset numworks      # <name>.nwa + .bin (the project's "name")
cmake --build --preset numworks-size                            # RAM = .data + .bss
cmake --build --preset numworks-install                         # owner only: USB install
cmake --preset numworks-emu && cmake --build --preset numworks-emu-shots   # also -run
cmake --build --preset numworks-host-shots                      # also -run
cmake --preset casio && cmake --build --preset casio            # <name>.g3a (casio-bench)
```

- The Casio presets need the fxSDK (installed on the dev Mac in `~/.local`).
- The NumWorks device commands need `arm-none-eabi-gcc` (Homebrew) and Node.js; nwlink 1.0.0
  comes through `npx`, since 0.0.16 crashes on recent Node.
- The emulator needs qemu and raylib (Homebrew) plus the device toolchain.
- `-DE_CARGO_FLAGS="--locked --offline"` builds without network once the crates are fetched.

Shortcuts at the root ([build](docs/build.md#shortcut-scripts)): `run_game.sh`, `run_editor.sh`,
`run_tests.sh`, `build_numworks.sh`, `run_numworks_install.sh`, `run_numworks_emu.sh`,
`build_casio.sh`; keep them in step with the presets.

Build notes:
- Sources are globbed under `src/engine/`, `src/game/` and `tests/test_*.c`: adding a file needs
  no build change. A new `g_*.c` must also be added to `tests/game_unity.h`.
- Tests link the engine built with `E_DEBUG` (`E_ASSERT` on). The game and the data are not
  linked into them: a test includes `city/data.c`, `small/data.c`, `bends/data.c`, `features/data.c` or `flow/data.c` (from `tests/assets/`), then `game_unity.h` to run
  the real game, or `E_TEST_GAME_STUBS()`. One executable cannot include both maps.
- Tests that check exact pool indices call `e_ai_set_enabled(e, 0)`, so the spawner stays out.
- `E_TEST_PPM_DIR=<dir>` before running a test writes its frames as PPM.

### Environment pitfalls (dev Mac)
- **No display while the Mac sleeps:** raylib cannot open a window and the desktop program
  crashes, `--screenshot` included. Verify rendering with
  `E_TEST_PPM_DIR`, `numworks-emu-shots` or `numworks-host-shots`, and look at the PNG.
- **ASan hangs at startup on this Mac.** Use UBSan; redo ASan runs on another machine.
- **No official Epsilon simulator** is installed. The emulators are our own
  (`platform/numworks/emu/` and `sim/`).

## Workflow

- **Branches** (the owner, 2026-11-29): there is no `develop` any more.
  - work directly on `main`, or on a branch from `main` (`feature/…`, `fix/…`, `chore/…`) when
    agents work in parallel, merged with `git merge --no-ff`;
  - commit on `main` only what builds and passes `ctest`;
  - a GitHub remote, `origin`, exists: never push unless the owner asks.
- **Commits:** in English, imperative and present tense ("Add the band rasterizer"), with a body
  explaining what and why.
- **Languages:** code, comments and docs in English. Talk to the owner in French.
- **Parallel agents** (the owner's usual method):
  - split work into tasks that own disjoint files;
  - land a contract header first, with stubs, so that dependent tasks can start in parallel;
  - each agent works in its own git worktree;
  - after each merge, rebuild and rerun `ctest`;
  - ask every agent for a French report with a review guide.
- **Documentation is part of the task:**
  - comment every public struct, field, constant and function in the headers (units, ranges,
    ownership, who calls it);
  - update `docs/guide.md` (where to change what), the page of `docs/` it concerns, and the
    Status section above in the same change;
  - keep `roadmap.md` about what is ahead; the docs carry no history of development stages;
  - the owner does not want the whole project searched for a one-line change.
- **Before calling a task done:**
  - the `desktop` build and `ctest` pass (warnings are errors there);
  - when device code changed, the `strict` preset and the `numworks` build pass too;
  - no file outside the task's ownership changed, or the change is reported;
  - performance claims are measured, not guessed, and host numbers are labelled as host.
- **Project tracking: AlPjM**, through the account-linked connector. The `alpjm` and
  `alpjm-prod` servers do not work.
  - Project "tinyengine": `01a2198c-9a22-7bd9-8f12-72f18ed89fb7`.
  - Note "Avancement": `01a219f7-a18e-795c-bd0b-a26c9a287ec2`. Update it after every merge, so
    a cut-off session can resume.
  - AlPjM holds the milestones and tasks.
