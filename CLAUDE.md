# tinyengine

Ultra-light 3D game engine in C for calculators, with a basic GTA III–like open world on top:
- a third-person camera;
- an orthogonal city with a short draw distance;
- pedestrians, traffic and drivable cars.

The design and the task history live in [plan.md](plan.md). Read the sections that match your
task before you start: §3 for the architecture, §5.3b for the living city (M5).

**Before searching the code, read [docs/guide.md](docs/guide.md)**: it maps every goal
("tune the cars", "add a prefab", "change the controls"…) to the exact file and symbol. Each
header opens with a comment describing its module.

## Status (keep this section current)

- **Done and merged into `develop` and `main`:**
  - M0–M2 and M4 (T0–T9): engine, compiler, open world;
  - M5 (T11–T14): generic characters, cars, road graph, pedestrian and traffic AI;
  - the NumWorks emulator and the device RAM fix;
  - M6: fog settings, weapons (pistol, rifle), health and death, crushing by
    cars, alerts and fleeing, player respawn, corpse/weapon/impact props, 150 street lamps.
- **Done in `develop`: the source formats of [docs/formats.md](docs/formats.md)** (the
  eight steps of its §10): step 2, JSON project, scene and object files instead of `game.toml`, Tiled and
  OBJ; step 3, terrain with four corner heights (sloped cells); the terrain grids in PGM
  images; step 4, object volumes (collisions, bridges, ceilings), zones and instance props
  (assets version 6); step 5, scenes and doors (assets version 7); object tilt (version 8)
  and limbed characters (version 9) with sprite impostors (version 10), for any object with
  one draw call (version 11); text: font, text table, 2D layer and HUD (version 12); cutscenes with subtitles, played
  by the engine, with an intro in the city (version 13). No audio. Only object attachments
  are left out. Gameplay stays in C.
- **Not verified on hardware:**
  - the NumWorks build runs correctly on the owner's calculator (tested by the owner);
  - the Casio add-in runs correctly on the owner's Graph 90+E (fxSDK installed on the dev Mac,
    see `platform/casio/README.md`). **T10 done: 25.5 fps overclocked to 191 MHz** (15.3 fps
    at 117 MHz; it was 11.7 / 20.0 before T10), measured with TinyBench (`docs/bench/`).
    T10 clips each triangle once per frame at bin time, sets it up once per frame (setup
    cache in the frame arena), draws the Casio bands straight into the VRAM (`e_render_to`,
    no `present` copy) and writes the sky only where nothing was drawn
    (`e_band_fill_sky`). Frames are byte-identical.
    **With the formats work and limbed characters (develop c4403ca): 24.0 fps at 191 MHz,
    14.4 at 117 MHz** (`docs/bench/casio-2026-11-28-limbed-characters.txt`): frame 41.6 ms
    (+6.3%), mostly transform +0.9 ms, update +0.9 ms, cull +0.2 ms; walking is the slowest
    segment (22.4 fps). Next targets if needed: floors (13 ms of the frame), then the parts
    of the limbed characters.
- **N0120 emulator** (2026-11-28, `platform/numworks/emu/`): runs the device code on QEMU's
  Cortex-M7 with a 550 MHz time model: 56 fps at the spawn point, 40–71 on long walks.
  **Roughly calibrated** (`NW_CPU_FACTOR` 1.8) on the owner's memory of the N0120: 30–60 fps,
  about 70 at most. Flash, RAM and screen timings are still assumptions.
- **Open (tracked in AlPjM):**
  - T4: the owner runs the hardware tests (NumWorks and Casio both run the game);
  - `G_MAX_CHARACTERS` is 12, which allows only 6 pedestrians once 4 AI cars exist;
  - AI cars respawn often (`G_AI_HIDDEN_LIMIT`, `G_AI_DESPAWN_DIST`);
  - the NE map edge shows the void;
  - the PVS gains only ~7%;
  - the draw distance is 26 m with the 3×3 chunk window;
  - NumWorks RAM margin is ~4.0 KB (`make -f Makefile.numworks size`);
  - owner's ideas not started: police and wanted level, pickups, night mode, cutting
    geometry past the fog end.

## Targets and hard constraints

| Target | CPU | Notes |
|---|---|---|
| Casio Graph 90+E | SH4A, ~118 MHz, **no FPU** | Reference CPU for every performance budget. Engine heap 200 KB |
| NumWorks N0120 | Cortex-M7 (STM32H725), 550 MHz max | The owner's model. Reference for the RAM budget. Engine heap 140 KB |
| Desktop | any | raylib front-end, for development and tests only (heap 140 KB, same as NumWorks) |

- Render at **320×222**, aim for **~24 fps on the Casio**.
- **≤ 200 KB of RAM** for the engine core: everything in `src/`, the game, and the engine heap.
  Platform SDK buffers (the Casio VRAM, raylib) do not count.
- **NumWorks hard limit:**
  - Epsilon 22.2.8 gives external apps **149 080 B** (0x240129A8–0x24037000) for
    `.data + .bss`; the stack is the OS's.
  - Today `.bss` = 145 036 B and `.data` = 8 B, which leaves 4 036 B.
  - `Makefile.numworks` links the `.bin` against that range, so an overflow fails `make` (the
    plain `.nwa` link does not catch it).
  - Check `make -f Makefile.numworks size` after adding any static.
- **Measured heap use:** persistent 49.3 KB, frame peak ~73 KB (host, `tests/bench_city.c`),
  total peak ~122 KB of 140 KB.
- Game content lives in flash as `static const` data and is read in place. The flash budget
  is **5 MB** (the owner's limit, `budget.flash_kb` 5120 in `assets/project.json`); the
  city takes ~180 KB.

## Conventions you must know

- **Generic features belong in the engine** (the owner, 2026-11-28): what another game would
  reuse goes in `src/` behind an `e_` API, driven by data where possible; `g_*` hold this
  demo game's policy. Moving existing game code into the engine needs the owner's go.

- **Units:**
  - `e_fx` is 16.16 fixed point, in metres;
  - angles are `e_angle` (uint16, 65536 = one turn), counter-clockwise seen from above,
    0 = north = −Z.
- **Axes:** right-handed, Y up, X east, Z south (scene array column = X, row = Z). Faces are
  CCW.
- **World grid** (`e_world.h`):
  - cells are 2 m, heights in 0.25 m steps, 16×16-cell chunks (32 m);
  - a 3×3 window of active chunks around the camera;
  - collisions use the grid and the objects' volumes, never meshes: sloped cells
    (`E_CELL_SLOPED`, four corners in the chunk's `e_slope` table; `E_CELL_STEEP` above
    45° is a wall going up), blocking volumes (`e_volume`, listed per chunk: walls, floors,
    bridges one walks under, ceilings), `E_STEP_MAX` = 0.5 m; bodies are axis-aligned
    square boxes (`e_body`), for the future limbed characters too; `E_CELL_SOLID` is left
    for hand-built test maps and the map border;
  - zones (`e_world_zones_at`, `DATA_TAG_*`) and instance props (`e_world_prop`,
    `DATA_PROP_*`, `DATA_INSTANCE_<SCENE>_<ID>`) are for the game's C code;
  - outside the map is a solid wall.
- **Rendering:**
  - 6 horizontal bands of 37 lines, RGB565 plus a 16-bit 1/z depth;
  - pixels go out only through the `present` callback, or are drawn straight into the
    platform's memory given by an `e_render_to` target (Casio VRAM, row stride);
  - the fog starts at 12 m and is full at `E_DRAW_DISTANCE` (26 m);
  - up to `E_MAX_DYNAMIC` (28) moving objects per frame through `e_draw_prefab*`;
  - one level-of-detail rule for placed and moving objects: full mesh (or posed parts), far
    mesh, sprite or box, nothing.
- **Asset pipeline** (formats: [docs/formats.md](docs/formats.md)):
  - `assets/project.json`: start scene and spawn, player object, sun, materials by name,
    budgets. `assets/test.project.json` extends it with the small test scene.
  - `assets/scenes/<name>.scene.json`: size, `pvs`, `roads`, sky and fog, terrain
    `materials`, `spawns`, `instances` (`id`, `object`, `pos`, `yaw` in degrees CCW).
  - Its terrain grids are binary PGM images next to it: `<name>.scene.ground.pgm` (material
    index per cell), `<name>.scene.heights.pgm` (twice the size: a 2×2 block `nw ne / sw se`
    of corner heights in 0.25 m steps per cell), optional `<name>.scene.flags.pgm` (1 no draw;
    no other flag).
  - `assets/objects/<name>.object.json`: `lod`, `meshes` (vertices in metres, convex CCW
    faces, UVs in texture repeats with v downward), optional `far_mesh`, `volumes`
    (convex prisms: `solid`, `detail`, `collision`, `zone` with a `tag`, `occluder`).
  - The project's `scenes` list says which scenes are compiled (`["city"]`; the test project
    `["test", "test_room"]`); a scene may set its follow camera distance (`camera`).
  - The compiler emits chunks, the PVS, palettes and the **road graph**. Roads must be straight,
    ≤ 8 cells wide, with rectangular junctions; otherwise the compiler stops with a clear
    error, or set `"roads": false` in the scene.
  - `data.h` exposes `DATA_PREFAB_<NAME>` (objects, in alphabetical order: never hard-code an
    index) and `DATA_GROUND_<NAME>` (terrain materials).
- **Art:** characters are 6 boxes (red shirt, skin, dark trousers) that walk and run, and every
  vehicle is a blue box. The car's lighter windscreen marks its front (−Z at yaw 0). The car
  has two levels (`lod` `[14, 14, 26]`): its 3D model, then 16-direction sprites (8 KB).
- **Fog** is set in `environment.fog` of the scene (`enabled`, `start`, `end` ≤ 26 m, `color`,
  default sky); the compiler bakes the colour into the shade LUT and the renderer reads the
  range from `e_game_data`.
- **Assets version** is `E_ASSETS_VERSION` 13.
- **Cutscenes** (version 13): `assets/cutscenes/*.cutscene.json` → `e_cutscene` (camera,
  actors, events, subtitles), or the same structs written in C. The engine plays them
  (`e_cutscene_play`, `_step`, `_event`, `_player`); `g_cutscene.c` freezes the world,
  reacts to events and puts the player back. A pauses past a waiting subtitle, SELECT skips.
  `start.cutscene` of the project is the intro; tests and benchmarks that start in the city
  call `g_cutscene_set_intro(0)`.
- **Text** (version 12): `font` and `texts` in `project.json`; C uses
  `e_text(data, DATA_TEXT_<NAME>)`, objects `"text:<name>"` props. `e_draw_text` and
  `e_draw_rect` are drawn over the 3D for one frame (`E_MAX_OVERLAY_ITEMS` 24 lines or
  rectangles, 256 characters). The font is X.Org `misc-fixed` 6×9 (public domain). The HUD
  (`g_hud.c`) shows health and weapon, and in the debug camera the frame rate and position.
- **Limbed characters** (version 9): an object's `character` (parts around joints, animations
  of [pitch, yaw, roll] keys) is posed part by part by the renderer at the full level when
  drawn with `e_draw_prefab_anim`. The player and the pedestrians have 6 parts and
  `idle`/`walk`/`run` (`g_characters_draw`).
- **Sprite impostors** (version 11): any object's `impostor` replaces its box at the impostor
  level with a camera-facing quad rendered by the compiler (one atlas per object, animated for
  a character); not for tilted objects. The player and the pedestrians use 8 directions, the
  car 16.
- **Orientation:** instances and dynamic objects have yaw, pitch and roll
  (R = Ry(yaw) Rx(pitch) Rz(roll), `e_draw_prefab_rot`); upright ones (pitch = roll = 0) keep
  the cheaper yaw-only path.
- **Scenes** (version 7): every scene of the project is an `e_game_data` (`g_game_data` is
  the start scene, the others `g_scene_<name>`, all in `g_scenes`, `DATA_SCENE_*`,
  `DATA_SPAWN_<SCENE>_<NAME>`). `e_set_scene` switches the engine; `g_scene_switch` (game.c)
  keeps only the player's state; a door is a zone tagged `door` with the props `to_scene`
  and `to_spawn`, used with USE.
- **Combat (M6):** characters have `health` (100), `weapon`, `ammo[2]`; X fires, SELECT
  switches weapons (and respawns in debug mode). Hitscan with auto-aim (`g_weapon.c`); a car
  above 3 m/s hurts and above 6 m/s kills; the dead lie as the `corpse` prefab, ignore intents,
  and a dead player respawns after 3 s with its weapons. `e_assets.h` is the contract with `compiler/`:
  change both together and bump the version.

## Layout

```
src/            Engine (C99). e_engine.h is the only header main/game need.
  e_types.h e_config.h e_assets.h   contract headers (types, limits, data format)
  e_math.h e_memory.* e_raster.* e_world.* e_camera.* e_anim.* e_text.* e_cutscene.*
  e_rendering.* e_roads.*
  e_engine.* e_hooks.c
game.c/.h       Gameplay: g_init/g_update, the frame order, the follow and driving camera,
                the debug camera. Uses the public engine API only, like every g_* module.
g_character.c/.h The generic character (player, pedestrians, story characters), g_intent,
                the character pool (G_MAX_CHARACTERS), g_set_player.
g_vehicle.c/.h  Cars: bicycle-model physics, grid collisions, entering/leaving/stealing,
                the driving camera values (G_MAX_VEHICLES).
g_ai.c/.h       Pedestrian and driver brains, and the spawner.
g_weapon.c/.h   Pistol and rifle.
g_hud.c/.h      Health and weapon on screen; frame rate and position in debug mode.
g_cutscene.c/.h The game around a cutscene, and its reactions to cutscene events.
data.c/.h       GENERATED by compiler/ from assets/. Never edit by hand: regenerate them.
main.c          Desktop front-end (raylib).
main_numworks.c NumWorks front-end (EADK). platform/numworks/: README, icon, emu/ (N0120
                emulator), sim/ (EADK on raylib, host UBSan build).
main_casio.c    Casio front-end (fxSDK / gint). platform/casio/: CMakeLists, README.
compiler/       Rust asset compiler: JSON project, scenes, objects + PNG → data.c / data.h (roads.rs, pvs.rs…).
assets/         Source assets: project.json, test.project.json (the small map), scenes/, objects/,
                cutscenes/, textures/, fonts/.
tests/          Host-side C unit tests: e_test.h + one test_*.c per executable; small/ = the small
                test map's generated data; game_unity.h builds the whole game into a test.
docs/devices.md Device setup, the hardware checklist and the measured device numbers.
```

## Gameplay model (M5)

- **One character type, `g_character`**, is used for the player, the pedestrians and the story
  characters.
  - A controller (`G_CTRL_PLAYER`, `G_CTRL_PEDESTRIAN`, `G_CTRL_SCRIPT`, `G_CTRL_NONE`) writes
    a `g_intent` (move, turn, run, jump, use).
  - `g_character_step` applies it the same way for everyone.
  - `g_set_player(i)` gives the controls to any character.
  - `G_CHAR_PERSISTENT` keeps a character from being despawned.
- **Cars** are driven by the same `g_intent`:
  - move is a target speed as a fraction of 14 m/s, turn is the steering, use leaves the car;
  - `g_vehicle_try_enter` takes the nearest car within 1.5 m and ejects an AI driver.
- **Frame order:** see `game.h`. In short: `g_ai_update` (spawner and round-robin brains), then
  the character steps, then the vehicle steps with their driver's intent, then the camera, then
  the draws.
- **Controls** (desktop keys in brackets):

  | Action | Button |
  |---|---|
  | Walk / drive | arrows |
  | Run | A [Z] |
  | Fire (hold) | X [A] |
  | Next weapon (hands, pistol, rifle) | SELECT [Backspace] |
  | Jump | B [X] |
  | Use: enter / leave a car | Y [S] |
  | Orbit the camera | L/R [Q/W] |
  | Respawn | SELECT in debug mode |
  | Cutscene: go on / skip | A [Z] / SELECT [Backspace] |
  | Debug free camera | START [Enter] |

- **Pools** are static arrays addressed by index, never by pointer across frames. Characters,
  cars and AI together take ~1.3 KB.

## Engine rules (`src/`)

- **C99**, no compiler extensions except behind macros in `e_types.h` (`E_INLINE`, `E_HOT`,
  `E_CLZ32`, `E_FAIL`…).
- **No `float`/`double`.** All maths is fixed point, because the Casio has no FPU. Floats are
  allowed only in `main.c`, `compiler/` and `tests/`. The CTest check `no_float_in_src`
  enforces it on `src/`, `game.*`, `g_*` and `data.*`.
- **No undefined behaviour:**
  - never left-shift a negative value; multiply by `E_FX_ONE` instead;
  - the NumWorks host build runs UBSan and aborts on any UB, so run `host-shots` after
    touching maths.
- **No `malloc`/`free`.** All memory comes from the engine heap (`e_memory.h`): a persistent
  arena, a per-frame arena reset every frame, and fixed-size pools. The game uses static pools.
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
- Every size limit is a constant in `e_config.h`, and every budget is checked with
  `E_STATIC_ASSERT` or at runtime in debug builds.

## Naming

- **Engine:**
  - public symbols use the `e_` prefix in snake_case (`e_world_height_at`);
  - types: `e_vec3`, `e_mesh`;
  - macros and constants: `E_` (`E_BAND_H`).
- **Game:** the `g_` prefix, and `G_` for constants.
  - File-local functions are `static` and carry their module prefix (`g_ch_`, `g_veh_`,
    `g_ai_`; plain `g_` in game.c), because the tests compile every game module as one
    translation unit.
  - Small hot helpers are `static E_INLINE` in headers.

## Commands

Update this section when the build changes.
- The Casio command needs the fxSDK (installed on the dev Mac in `~/.local`; put
  `~/.local/bin` on the PATH).
- The NumWorks device commands need `arm-none-eabi-gcc` (Homebrew) and Node.js; nwlink 1.0.0
  comes through `npx`, since 0.0.16 crashes on recent Node.
- The NumWorks emulator (`sim*`) needs qemu and raylib (Homebrew) plus the device toolchain;
  the host build (`host*`) needs raylib only.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DE_WERROR=ON && cmake --build build   # desktop + tests
./build/tinyengine                                            # run with raylib
./build/tinyengine --frames 60 --screenshot out.png           # fixed dt, save the 320x222 frame, quit
ctest --test-dir build --output-on-failure                    # unit tests + no_float_in_src
cc -O2 -std=c99 -DNDEBUG -Isrc -I. -Itests tests/bench_city.c src/e_*.c -o build/bench_city -lm \
  && ./build/bench_city                                       # host city-frame benchmark (add -DE_PROFILE_RASTER for counters)
cargo run --manifest-path compiler/Cargo.toml -- assets/ -o . --report  # regenerate data.c / data.h
cargo run --manifest-path compiler/Cargo.toml -- assets/ --project test.project.json -o tests/small  # small test map
cargo test --manifest-path compiler/Cargo.toml                 # compiler tests
cargo clippy --manifest-path compiler/Cargo.toml --all-targets -- -D warnings
cd platform/casio && fxsdk build-cg                           # Casio .g3a
make -f Makefile.numworks                                     # NumWorks .nwa + .bin linked against the device RAM
make -f Makefile.numworks size                                # device ELF section sizes (.data/.bss = RAM)
make -f Makefile.numworks run                                 # install on a calculator over USB (owner only)
make -f Makefile.numworks sim-run                             # N0120 emulator: device code, 550 MHz timing (window)
make -f Makefile.numworks sim-shots                           # scripted emulator run: timing report, PNGs in platform/numworks/build-emu/shots/
make -f Makefile.numworks host-run                            # main_numworks.c on this Mac's CPU (window, speed meaningless)
make -f Makefile.numworks host-shots                          # scripted host run (UBSan), PNGs in platform/numworks/build-sim/shots/
```

Build notes:
- `src/*.c`, the root `g_*.c` modules and `tests/test_*.c` are globbed (CMake, the Casio
  CMakeLists and `Makefile.numworks`), so adding a file needs no build change. A new `g_*.c`
  must also be added to `tests/game_unity.h`.
- Every `g_*.c` includes `game.h`, which includes all the module headers and holds the shared
  static inline helpers.
- Tests link `tinyengine_core_dbg` (built with `E_DEBUG`, so `E_ASSERT` is on).
  - The game and `data.c` are not linked into tests.
  - A test that calls `e_init` either adds `E_TEST_GAME_STUBS()`, or includes a data file
    (`small/data.c` or `../data.c`) and then `tests/game_unity.h` to run the real game.
  - One executable cannot include both maps, hence the `*_city.c` variants.
  - Tests that check exact pool indices call `g_ai_set_enabled(0)`, so the spawner stays out.
- Set `E_TEST_PPM_DIR=<dir>` before running a test to write its frames as PPM.
- Options: `-DE_TARGET=desktop|numworks|casio`, `-DE_WERROR=ON`,
  `-DE_STRICT_CONVERSION=ON` (adds `-Wconversion -Wsign-conversion` to device code).

### Environment pitfalls (dev Mac)
- **No display for agents:** raylib cannot open a window. Verify rendering with
  `--screenshot`, `E_TEST_PPM_DIR`, `sim-shots` or `host-shots`, and look at the PNG.
- **ASan hangs at startup on this Mac.** Use UBSan; redo ASan runs on another machine.
- **No official Epsilon simulator** is installed. The emulators are our own
  (`platform/numworks/emu/` and `sim/`).

## Workflow

- **Branches:**
  - `main` is the stable branch;
  - `develop` is the integration branch;
  - every task gets its own branch from `develop`: `feature/…`, `fix/…` or `chore/…`.
- **Merging:**
  - Claude may merge a task branch into `develop` with `git merge --no-ff`, after its build and
    `ctest` pass on top of the current `develop`;
  - Claude may also merge `develop` into `main` (`--no-ff`) when the owner asks for it or when a
    milestone is finished and fully green;
  - never commit directly on `main` or `develop`, apart from those merge commits;
  - there is no git remote yet, so there are no pull requests; never push unless the owner adds
    a remote and asks.
- **Commits:** in English, imperative and present tense ("Add the band rasterizer"), with a body
  explaining what and why.
- **Languages:** code, comments and docs in English. Talk to the owner in French.
- **Parallel agents** (the owner's usual method):
  - split work into tasks that own disjoint files (plan.md §5);
  - land a contract header first, with stubs, so that dependent tasks can start in parallel;
  - each agent works in its own git worktree;
  - after each merge, rebuild and rerun `ctest`;
  - ask every agent for a French report with a review guide.
- **Documentation is part of the task:**
  - comment every public struct, field, constant and function in the headers (units, ranges,
    ownership, who calls it);
  - update `docs/guide.md` (where to change what) and the Status section above in the same
    change;
  - the owner does not want the whole project searched for a one-line change.
- **Before calling a task done:**
  - the desktop build with `-DE_WERROR=ON` and `ctest` pass;
  - `-DE_STRICT_CONVERSION=ON` and `make -f Makefile.numworks` still pass when device code
    changed;
  - no file outside the task's ownership changed, or the change is reported;
  - performance claims are measured, not guessed, and host numbers are labelled as host.
- **Project tracking: AlPjM**, through the account-linked connector. The `alpjm` and
  `alpjm-prod` servers do not work.
  - Project "tinyengine": `01a2198c-9a22-7bd9-8f12-72f18ed89fb7`.
  - Note "Avancement": `01a219f7-a18e-795c-bd0b-a26c9a287ec2`. Update it after every merge, so
    a cut-off session can resume.
  - Milestones M0–M5 and tasks T0–T14 live there.
