# Architecture

How the parts of Quart16 fit together. Details are in [rendering.md](rendering.md),
[world.md](world.md), [gameplay.md](gameplay.md), [memory.md](memory.md) and
[build.md](build.md); to find a file, use [guide.md](guide.md).

## Goals that shape everything

| Constraint | Consequence |
|---|---|
| No FPU on the Casio SH4A | All maths is fixed point: `e_fx` (16.16, metres), `e_angle` (65536 per turn). No `float` or `double` in `src/` (a test enforces it) |
| 149 080 B of RAM for a NumWorks external app | One static heap, no framebuffer (the frame is drawn in bands), no `malloc` |
| ~117 MHz on the Casio | No division per pixel, reciprocal look-up tables, little work per frame that grows with the map |
| Content larger than RAM | Game data is `static const`, read in place from flash; only the 3×3 chunks around the camera are active |
| Several platforms | The engine does no I/O: the platform owns the loop, the input, the clock and the screen |

The screen is 320×222 RGB565 on every target, with a view depth limit of 26 m.

## Layers

```
 platform      main.c (raylib)   main_numworks.c (EADK)   main_casio.c (gint)
               platform/common, platform/casio, platform/numworks
                     |  e_engine.h: e_init, e_update, e_render(_to), hooks
 game          src/game          g_init / g_update, definitions, rules
                     |  e_engine.h, e_play.h and the module headers
 engine        src/engine
                 logic/      entities and their messages, loadgroups, gamestates
                 ui/         panels: menus and overlays (on logic/ and the 2D layer)
                 play/       actors, vehicles, AI, cameras, cutscenes, frame order
                 render/     pipeline, camera, rasterizer, 2D layer, characters
                 world/      grid, volumes, collisions, raycast, roads
                 core/       types, limits, fixed-point maths, heap, default hooks
                 e_engine.*  the engine state and the public entry points
                 e_assets.h  the read-only data format
                     |  reads in place
 data          data.c / data.h   generated into the build directory
                     ^
 host tools    workflow/compiler      projects/<game>/ -> data.c / data.h
               workflow/formats       reading and writing the files of a project
               workflow/test_assets_gen   code -> textures and terrain grids in tests/assets/
               workflow/editor        the editor of a game's project
```

### Front-ends (`main*.c`, `platform/`)

A front-end does five things in a loop: read the keys into an `e_input` (held and newly
pressed buttons), measure the frame time, call `e_update`, call `e_render` or `e_render_to`,
and show the result. It also provides the platform hooks, `e_platform_time_us` (statistics),
`e_assert_fail` (debug builds) and `e_platform_save_write` / `_read` (the saved game,
`core/e_save.h`); weak defaults are in `src/engine/core/e_hooks.c`.

| | Desktop | NumWorks | Casio |
|---|---|---|---|
| Band output | rebuilt into an RGBA image | pushed to the screen band by band | drawn straight into the VRAM (`e_render_to`) |
| Time step | measured, at most 0.1 s; 1/60 s fixed with `--frames` | measured, at most 0.1 s | measured, at most 0.1 s |
| Clock | raylib | 1 ms (EADK) | gint profiler, or a 1 ms timer |

The two calculator front-ends share `platform/common/frontend.c` (time step, text formatting
without `printf`).

### Engine (`src/engine/`)

C99, one public entry header, `e_engine.h`. Directories depend downwards:

| Directory | Holds | Uses |
|---|---|---|
| `core/` | `e_types.h`, `e_config.h` (every limit), `e_math.*`, `e_memory.*`, `e_hooks.c`, `e_save.*` (the blob of a saved game) | nothing else |
| `e_assets.h` | the data contract with the compiler (`E_ASSETS_VERSION`) | `core/` |
| `world/` | `e_world*` (cells, volumes, movement, raycast), `e_roads.*` | data, `core/` |
| `render/` | `e_rendering*`, `e_render_*`, `e_raster*`, `e_camera.*`, `e_text.*`, `e_anim.*` | `world/`, data, `core/` |
| `ui/` | `e_ui*` | the public API, `logic/` |
| `play/` | `e_play*`, `e_actor*`, `e_vehicle*`, `e_ai*`, `e_game_camera.*`, `e_cutscene.*` | the public API, the world and the camera; the cutscene player also queues into the renderer |
| `e_engine.*` | the `e_engine` struct, which owns all of the above | everything |

`e_engine.h` includes `e_types.h`, `e_config.h`, `e_assets.h`, `e_math.h`, `e_camera.h` and
`e_world.h`. A game that uses the gameplay modules also includes `e_play.h`, which includes
`e_actor.h`, `e_vehicle.h`, `e_ai.h` and `e_game_camera.h`. Headers ending in `_internal.h`
belong to the engine (and to tests that measure its internals). Includes are flat, so header
names are unique across the tree.

### Game (`src/game/`)

The demo game. The engine calls two functions that the game must define: `g_init`, once at the
end of `e_init`, and `g_update`, at every `e_update`. The game decides what exists (its actor
and vehicle types, pool sizes, tuning), what the buttons do, its rules, and what is drawn each
frame. See [gameplay.md](gameplay.md#the-demo-game).

### Host tools (`workflow/`)

A Cargo workspace. `compiler/` turns a game's project (`projects/<game>/`) into `data.c` and `data.h`; the
build runs it. `formats/` holds the source file types, which it shares with the editor.
`test_assets_gen/` writes the textures and terrain grids of the demo and test
assets and is run by hand. `editor/` is the future editor ([editor.md](editor.md)). None of them
runs on a calculator, and the game build compiles only the compiler and `formats/`.

## One frame, from input to pixels

```
front-end    keys -> e_input { held, pressed }, dt
   |
e_update     g_update(e, in, dt)                                    E_STAGE_UPDATE
   |           game writes intents for the actors it controls
   |           e_play_update: AI -> actors -> game hooks -> vehicles -> corpse clock
   |           camera (follow or free)
   |           e_play_draw, e_draw_prefab*, e_draw_text, e_draw_rect   (queued)
   |
e_render(_to)  frame arena emptied
   |           cull: active chunks, frustum, PVS, level of detail   E_STAGE_CULL
   |           transform: grid, meshes, sprites -> screen           E_STAGE_TRANSFORM
   |             triangles, clipped and sorted by band
   |           for each of the 6 bands:                             E_STAGE_RASTER
   |             clear, fill the triangles, sky, 2D layer
   |             present(user, y, h, pixels)                        E_STAGE_PRESENT
   |           queues of dynamic objects and 2D elements emptied
   |
front-end    show the screen (dupdate() on the Casio)
```

Two consequences follow:

- **Drawing requests last one frame.** `e_draw_prefab*`, `e_draw_text` and `e_draw_rect` fill
  small queues that the next `e_render` consumes; call them every frame from `g_update`.
- **The camera is read at render time.** The game moves `e_engine_camera(e)` during the update;
  the active chunks and the visibility sets follow it.

`e_get_stats` returns the times of the five stages and the pipeline counters of the last frame.

## Ownership and lifetime

| Thing | Owner | Where it lives | Lifetime |
|---|---|---|---|
| Main loop, input, clock, screen | platform | platform code | the program |
| Engine state (camera, world, renderer, cutscene player, module pointers) | engine | persistent arena of the heap | from `e_init` |
| Band colour and depth buffers | renderer | persistent arena | from `e_init` |
| Actor, vehicle and AI pools | gameplay modules | persistent arena, allocated in `g_init` | from `g_init` |
| Per-frame buffers | renderer | frame arena (the rest of the heap) | one `e_render` |
| Types, tuning, per-slot game data, game state | game | the game's `static` and `static const` | the program |
| Maps, meshes, textures, texts, cutscenes | data | flash | read only |

The heap is one array, `E_HEAP_SIZE` bytes. All persistent allocations happen inside `e_init`
(the heap is sealed when `g_init` returns). `e_init` may be called again, which restarts the
heap: tests do that. There is one engine per program.

Actors and vehicles are addressed by **index**. A slot is reused after a removal, so a game
stores indices, never pointers, across frames, and learns of changes through the events of
`e_play.h`.

## The engine/game boundary

The rule: **what another game would reuse belongs in the engine**, behind an `e_` API and
driven by data or by `const` structs; `src/game` holds this game's choices.

The engine offers the game:

- the public API of `e_engine.h` (lifecycle, camera, world, drawing, text, cutscenes);
- the gameplay modules, each started from `g_init` and each optional: a module that is not
  started costs no heap, and one that is never referenced is left out of the binary where the
  linker can do it (desktop and NumWorks, see [build.md](build.md));
- three insertion points: `g_init` / `g_update`, the hooks of `e_play_update`
  (`actor_acted`, `actors_done`) and the single event listener (`e_play_set_listener`);
- free values for the game: eight intent bits (`E_INTENT_GAME`), controller numbers from
  `E_CTRL_GAME`, actor flags `E_ACTOR_GAME_FLAGS`, vehicle flags `E_VEHICLE_GAME_FLAGS`, the
  brain structs of the entities the engine's AI does not drive.

The engine never calls anything else of the game and holds no name of the demo's assets: the
game passes prefab numbers, ground values and animation names in its structs.

## Building another game

The build compiles whatever is below `src/game/` together with the data of one asset project,
so a new game replaces the demo's files:

1. Put the game's `.c` and `.h` files in `src/game/` (all `.c` files there are compiled; no
   build file changes). It must define `g_init` and `g_update`.
2. Point the build at its asset project (required: the build never picks one itself):
   `cmake --preset desktop -DE_GAME_PROJECT=path/to/project.json`. The path is relative to the
   repository root or absolute; the project's folder holds its `scenes/`, `objects/`,
   `textures/`... ([formats.md](formats.md)).
3. Configure with `-DE_BUILD_TESTS=OFF`: the tests include the demo game
   (`tests/game_unity.h` lists its modules) and expect its assets.
4. The Casio benchmark TinyBench also depends on the demo (it includes `g_cutscene.h`), so
   keep it off unless the new game provides that header and function.

[gameplay.md](gameplay.md#a-minimal-game) has a complete small game written for these steps. It
was built this way for the desktop, the NumWorks and the Casio.

On the Casio, every engine object is linked, so the modules a game does not use still take
flash there.

## Conventions

| Topic | Convention |
|---|---|
| Axes | Right-handed, Y up, X east, Z south (scene arrays: column = X, row = Z). North is −Z |
| Distances | `e_fx`, 16.16 metres; mesh vertices and chunk positions in 8.8 |
| Angles | `e_angle`, 65536 = one turn, counter-clockwise seen from above, 0 = north |
| Winding | Front faces are counter-clockwise seen from outside |
| Colours | RGB565 (`e_color`) |
| Names | engine `e_` / `E_`, game `g_` / `G_` |

## Determinism

The same inputs and time steps give the same frames: the engine has no clock of its own, the
AI draws its random numbers from a seeded generator, and the renderer's raster paths are
pixel-identical. `--frames` on the desktop, `EADK_SIM_DT_MS` in the NumWorks host build, the
N0120 emulator's modelled clock and the frame hashes of `bench_city` rely on this.
