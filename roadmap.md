# Roadmap

What is ahead. How the current engine works is described in [docs/](docs/architecture.md).
Anything marked "to settle" has not been decided.

## Logic

Entities, loadgroups and gamestates are in place ([docs/logic.md](docs/logic.md)). Ahead:

- **Content in the city**: it has no entity yet; the demo of the module is the small test project.
- **Saving, what is left**: the calculators' storage has never been checked on purpose
  ([devices](docs/devices.md#saving-on-the-calculators-never-run)); a game data change refuses
  the old saves.

**Lifts** will be made with the cutscene system (the owner, 2026-12-02): a cutscene plays the
ride, then the player is placed at the arrival (a teleport or a scene change). The engine gets no
moving floors for them. No lift has been made yet.

## Editor

A Hammer-like editor of a whole game's content, as `workflow/editor`: specification and
milestones in [docs/editor.md](docs/editor.md). M0 to M9 are done (prototype, writable
source formats, shell, map, terrain, objects, blocks of maps, gamestates, cinematics and animations, project settings and folders).

Known limits of the editor:

- Renames are not followed everywhere: a cutscene in other scenes, an animation in cutscenes, names
  in another main gamestate, and nothing in C. A loadgroup cannot be renamed.
- Painting the faces of blocks takes a click per face. The far mesh of an object is not edited.

## Types in JSON

The cars, the pedestrians and the weapons have profiles ([formats §3.2](docs/formats.md#32-profile-files)).
Still in C (`src/game/g_defs.h`): the player, entering and leaving a car, its camera, the animations;
the police levels (`g_police.c`, their weapons are roles). Not done: the
weapon menu has a slot per weapon (8), it does not grow with the pool.

## Measurements on the calculators

Testers run the current builds regularly on their calculators (the owner, 2026-12-02), but no
measurement of the current build is recorded. To do:

- run the [hardware checklist](docs/devices.md#hardware-checklist) on both calculators;
- TinyBench on the Casio at both clocks and add the report to
  [docs/bench](docs/bench/README.md). The last measurement is of an older build (24.0 fps at
  191 MHz, 14.4 at 117 MHz, 2026-11-28); sprite impostors, text, cutscenes and the current
  renderer and gameplay modules have never been measured there. Next targets if the frame rate
  needs them: floors, then the parts of the limbed characters;
- the cost of sloped textured ground on the Casio, before building much content on slopes;
- the speed of the N0120 standing at the spawn point, to calibrate the emulator's model.

## Features

- **Cutting geometry past the fog end**: a scene with a short fog could draw less than the
  26 m draw distance.

Open design questions:

- camera settings per zone;
- sprites of their own for the scenes with another sun than the start one (they keep its light);
- pedestrians on bridges: a walkable cell has one level. Roads have heights, but cars on a bridge
  have never been tried.

## Not planned for now

The owner set these aside (2026-12-02); they come back only on the owner's request:

- moving floors and platforms (lifts are cutscenes, see [Logic](#logic));
- triggers touched by others than the player;
- several save slots, and saving the cars, the people and the police;
- object attachments ([formats §5.4](docs/formats.md#54-attachments): weapon in hand, driver's
  seat, car door);
- night mode;
- pools per scene or zone.

## Known issues

| Issue | Where |
|---|---|
| The collision profile of the ramps is 0.25 m above the ramp model at its three inner cell edges | `workflow/test_assets_gen/src/terrain.rs` (`RAMP_PROFILE`), `projects/TinyCity/objects/ramp.object.json` |
| `drive_across_the_city` asserts on host timings and can fail on a loaded machine | `tests/test_city.c` |
| `E_NUMWORKS_LTO=ON` builds the app but fails to link the emulator (`guest.c is not in the OS region`) | `platform/numworks/emu/guest.ld` |
| The ban on spawning or removing from inside the play listener is documented, not enforced; there is one listener per engine | `src/engine/play/e_play.h` |
| The desktop program crashes, instead of reporting an error, when no display is available (also with `--screenshot`) | `main.c` |
| In the demo city, the north-east edge of the map shows the void | `projects/TinyCity/scenes/city.scene.json` |

## Open limits

| Limit | Detail |
|---|---|
| NumWorks RAM | 5 360 B free of 149 080 |
| Draw distance | at most 26.18 m with the 3×3 chunk window, 52.4 m in the far view (5×5) ([guide](docs/guide.md#draw-distance)) |
| Visibility sets | little gain on the demo city: 3.76 chunks drawn on average instead of 4.00 on random cameras (`test_city`) |
| Vehicle types | `half_l` ≤ 5 × `probe_half` (a bus of 11 m with probes of 1.2 m); at most 40 m/s |
| Sharp junctions | between roads under about 70°, cars cut the corner by up to 1.6 m (`test_bends`) |
| Cars and obstacles | drivers wait for the player or another actor that stands in the road, without end |
| Driving | the heuristics of the traffic are tuned for the demo car, and grow with the length of a longer vehicle; a bus swings wide at the junctions (2.2 m beside the roads of `bends`, `test_long_vehicles`), and a vehicle turns around its centre |
| Demo pools | 12 characters leave room for only 6 pedestrians once 4 AI cars exist |
| Demo traffic | AI cars respawn often (`G_AI_HIDDEN_LIMIT`, `G_AI_DESPAWN_DIST`) |
| Demo content | the city has no door; only the test maps have one |
| Casio flash | every engine object is linked: unused modules cost flash. Removing unused sections saved 2.9 KB in a trial never run on a calculator |
| Another game | its sources must replace `src/game/`; the tests and TinyBench depend on the demo |

## Not verified

- No measurement of the current build on a calculator (testers run it regularly).
- The VS Code files have not been tried in the editor.
- The desktop window has not been tried by hand on the current build (only its screenshot
  option: frame 60 is pixel-identical to the previous build's).
- CMake 3.20, the stated minimum, has not been tried (4.4.3 was used).
- The ccache path of the build (ccache is not installed on the development Mac).
- An LTO NumWorks build on a calculator.
