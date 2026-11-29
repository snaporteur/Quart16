# Roadmap

What is ahead. How the current engine works is described in [docs/](docs/architecture.md).
Anything marked "to settle" has not been decided.

## Data-driven events

The next project: describe what happens in a game (missions, doors, pickups, reactions) as
data instead of C.

**Design direction** (discussed with the owner):

- **Rules that react to triggers**: when something happens, and optionally under a condition,
  do one or several actions.
- **Indexed by trigger**, so that an event only looks at the rules it concerns.
- **Compiled to `const` tables** by the asset compiler and read from flash.
- **Fixed-size state** (flags, counters, timers), declared as limits in `e_config.h`.
- **No scripting language.**
- **An escape hatch to C** for what the rules cannot express.
- It plugs into the **single play listener** (`e_play_set_listener`).

**What exists to build on:** the play events (`E_PLAY_*`: spawns, damage, deaths, revival,
player and vehicle changes, hits), cutscene events (`e_cutscene_event`), zones with tags and
instance properties (`e_world_zones_at`, `e_world_prop`), scene switching, and names turned
into `DATA_*` constants by the compiler.

**To settle:**

- The demo already uses the listener (`g_on_event` in `game.c`): either the event system owns it
  and forwards to the game, or the engine allows more than one.
- The listener runs inside the call that caused the event and must not spawn or remove actors
  or vehicles: actions that do so have to be queued and run from the frame.
- Zones only answer "which zones contain this point": triggers on entering or leaving need that
  state to be tracked.
- The file format, the set of triggers, conditions and actions, and where the state is saved
  across scenes.

## Editor

A Hammer-like editor of scenes and objects, as `workflow/editor`, a new member of the Cargo
workspace. It can use the compiler as a library (`source::Sources::load`,
`compile::compile_sources`), which needs these changes first:

- the library stops at the **first error**: an editor needs all of them;
- errors about texts name the text but **no file and line** (JSON syntax errors do);
- the source types can only be read: there is **no writing** of the source files back;
- every compilation **rereads the textures and the font** from disk.

The formats are ready for it: stable instance identifiers, names instead of indices, plain
JSON and PGM files ([formats](docs/formats.md)).

## Types in JSON

Actor and vehicle types (`e_actor_type`, `e_vehicle_type`) are `const` structs written in C
(`src/game/g_defs.c`). Define them in asset files instead, compiled to the same tables, with
the vehicle limits checked by the compiler.

## Measurements on the calculators

The current build has never run on a calculator. To do:

- run the [hardware checklist](docs/devices.md#hardware-checklist) on both calculators;
- TinyBench on the Casio at both clocks and add the report to
  [docs/bench](docs/bench/README.md). The last measurement is of an older build (24.0 fps at
  191 MHz, 14.4 at 117 MHz, 2026-11-28); sprite impostors, text, cutscenes and the current
  renderer and gameplay modules have never been measured there. Next targets if the frame rate
  needs them: floors, then the parts of the limbed characters;
- the cost of sloped textured ground on the Casio, before building much content on slopes;
- the speed of the N0120 standing at the spawn point, to calibrate the emulator's model.

## Features

- **Object attachments** ([formats §5.4](docs/formats.md#54-attachments)): named points on an
  object (weapon in hand, driver's seat, car door), compiled and queried by the game.
- **Police and wanted level.**
- **Pickups.**
- **Night mode.**
- **Cutting geometry past the fog end**: a scene with a short fog could draw less than the
  26 m draw distance.

Open design questions:

- camera settings per zone;
- a light of their own for interiors instead of the global sun (one more precomputed light per
  face and scene);
- pedestrians and traffic on bridges need objects that declare pavements and lanes.

## Known issues

| Issue | Where |
|---|---|
| A road graph in a scene other than the start scene gives a `data.c` that does not compile: the graph is declared as `s_roads` but referenced by the scene's prefixed name | `workflow/compiler/src/emit_c/roads.rs` |
| The collision profile of the ramps is 0.25 m above the ramp model at its three inner cell edges | `workflow/test_assets_gen/src/terrain.rs` (`RAMP_PROFILE`), `assets/objects/ramp.object.json` |
| `drive_across_the_city` asserts on host timings and can fail on a loaded machine | `tests/test_city.c` |
| `E_NUMWORKS_LTO=ON` builds the app but fails to link the emulator (`guest.c is not in the OS region`) | `platform/numworks/emu/guest.ld` |
| The ban on spawning or removing from inside the play listener is documented, not enforced; there is one listener per engine | `src/engine/play/e_play.h` |
| The desktop program crashes, instead of reporting an error, when no display is available (also with `--screenshot`) | `main.c` |
| In the demo city, the north-east edge of the map shows the void | `assets/scenes/city.scene.json` |

## Open limits

| Limit | Detail |
|---|---|
| NumWorks RAM | 5 416 B free of 149 080 |
| Draw distance | at most 26.18 m with the 3×3 chunk window ([guide](docs/guide.md#draw-distance)) |
| Visibility sets | little gain on the demo city: 3.76 chunks drawn on average instead of 4.00 on random cameras (`test_city`) |
| Vehicle types | `half_l` ≤ 3 × `probe_half`; at most 40 m/s |
| Driving | several heuristics of the traffic (obstacle look-ahead, braking, lost-lane distance) are constants of `e_ai_traffic.c` tuned for the demo car |
| Demo pools | 12 characters leave room for only 6 pedestrians once 4 AI cars exist |
| Demo traffic | AI cars respawn often (`G_AI_HIDDEN_LIMIT`, `G_AI_DESPAWN_DIST`) |
| Demo content | the city has no door; only the test maps have one |
| Casio flash | every engine object is linked: unused modules cost flash. Removing unused sections saved 2.9 KB in a trial never run on a calculator |
| Another game | its sources must replace `src/game/`; the tests and TinyBench depend on the demo |

## Not verified

- No calculator test of the current build.
- The VS Code files have not been tried in the editor.
- The desktop window has not been tried by hand on the current build (only its screenshot
  option: frame 60 is pixel-identical to the previous build's).
- CMake 3.20, the stated minimum, has not been tried (4.4.3 was used).
- The ccache path of the build (ccache is not installed on the development Mac).
- An LTO NumWorks build on a calculator.
