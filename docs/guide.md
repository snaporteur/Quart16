# Where to change what

Use this map to go straight to the right file. **Read [CLAUDE.md](../CLAUDE.md) first** for the
rules and conventions, and use this guide for locations. Every change that moves things updates
it: a row that no longer matches the code is a bug.

Each `.h` file opens with a comment that explains its module: read that before the `.c`.

Abbreviations: `engine/` = `src/engine/`, `game/` = `src/game/`, `compiler/` =
`workflow/compiler/src/`. "Rebuild" means `cmake --build --preset <preset>`, which also
recompiles changed assets.

## 1. Frequent changes, by goal

### Tuning the demo game

| I want to… | Edit | Then |
|---|---|---|
| Change the fog (start, end, colour, off) | `environment.fog` in `projects/TinyCity/scenes/city.scene.json` | rebuild |
| Change the sky colour | `environment.sky` in the scene file | rebuild |
| Change the sun or the ambient light of a scene | `environment.sun` of the scene (Map properties) | rebuild |
| Choose which game is built | `-DE_GAME_PROJECT=projects/<game>/project.json` when configuring (required, nothing guessed; `CMakeLists.txt`); the scripts take it from the environment, `run_game.sh` defaults to TinyCity ([build](build.md#presets)) | reconfigure, rebuild |
| Rename the game, its programs and its calculator app | `name` in `projects/TinyCity/project.json`; read by `CMakeLists.txt` (`E_GAME_NAME`) | reconfigure, rebuild |
| Change a shortcut script (play, editor, tests, NumWorks, Casio) | `run_*.sh`, `build_*.sh` at the root ([build](build.md#shortcut-scripts)) | — |
| Change which object is the player, a weapon, a corpse… | `objects` in `projects/TinyCity/project.json` (Project Settings > Objects); a new role: `objects` in `classes.json`, then `DATA_OBJECT_<ROLE>` in `g_defs.c` | rebuild |
| Add a car or a pedestrian, change how often one comes | the pools `car` and `pedestrian` of `objects` in `projects/TinyCity/project.json` (Project Settings > Objects) | rebuild |
| Add a pool | `objects` of `classes.json` (`vehicles` or `actors`), its value in the enum, then its types and its `e_type_pool` in `g_defs.c`, `G_POOL_*` in `g_defs.h`, the assert of `g_logic.c` | rebuild |
| Change how types are drawn | `e_ai__pick` (`engine/play/e_ai_internal.h`), `e_play__pool_type` (`e_play_internal.h`) | rebuild, `test_play` |
| Add a field to the profiles | the table in `workflow/formats/src/profile.rs`, then `G_CAR_TYPE` or `G_PEDESTRIAN_TYPE` in `g_defs.c`, `G_WPN_DEF` in `g_weapon.c`; every profile file | rebuild |
| Start a gamestate | `gamestates` in `project.json` (global) or `start.gamestates` of a scene | rebuild |
| Move the player spawn point | `spawns.start` in `projects/TinyCity/scenes/city.scene.json` (`yaw` in degrees counter-clockwise, 0 = north); `start` in `projects/TinyCity/project.json` names the scene and the spawn | rebuild |
| Change walk, run and jump speeds, character size, health | the player: `G_WALK_SPEED`, `G_RUN_FACTOR`, `G_JUMP_SPEED`, `G_CHAR_*` in `game/g_defs.h`; the pedestrians: `projects/TinyCity/profiles/*.actor.json` | rebuild |
| Change the follow camera | `G_CAM_*` (on foot), `G_VEH_CAM_*` (driving) in `game/g_defs.h`; elevations, lag rates, clearance in `g_camera_config` (`game/g_defs.c`); a scene's distance: `camera` in its file | rebuild, `test_game` |
| Change the camera on a dead player | `G_CAM_DEAD_FOCUS` in `g_defs.h` | rebuild |
| Add a truck, a bus, any long vehicle | an object and a `.vehicle.json` profile (`half_l` ≤ 5 × `probe_half`), in the pool `car` of `project.json` (`truck` and `bus` of `tests/assets/` are the examples); what grows with the length: `e_traffic_more` (`play/e_ai_traffic.c`), the probes and circles of `play/e_vehicle.c`, `G_VEH_CAM_*` (`g_defs.h`) | rebuild, `test_long_vehicles` |
| Tune car handling and size | `projects/TinyCity/profiles/*.vehicle.json` ([formats §3.2](formats.md#32-profile-files)); entering, leaving and the camera: `G_VEH_*` in `g_defs.h`. The tests use `tests/assets/profiles/` | rebuild |
| Tune when a car hurts or kills | `crush_*` of its profile; logic in `e_veh__crush` (`engine/play/e_vehicle.c`) | rebuild, `test_death` |
| Change how many pedestrians or cars appear, and where | `G_AI_PEDESTRIANS`, `G_AI_CARS`, `G_AI_SPAWN_*`, `G_AI_DESPAWN_DIST`, `G_AI_HIDDEN_LIMIT` in `g_defs.h` | rebuild, `test_ai` |
| Change the pool sizes | `G_MAX_CHARACTERS`, `G_MAX_VEHICLES` in `g_defs.h` | check `E_MAX_DYNAMIC` and the 1.5 KB assert in `game.c`, and the `numworks-size` target |
| Tune corpses, flight and alerts | `G_AI_CORPSE_*`, `G_AI_*_ALARM_RADIUS`, `G_AI_ALERT_FLEE_TIME`, `G_AI_FLEE_*` in `g_defs.h`; `G_WPN_ALARM_RADIUS` in `g_weapon.h` for shots | rebuild |
| Tune pedestrian walking | `G_AI_PED_*`, `G_AI_CROSS_TIME`, `G_AI_DODGE_TIME`, `G_AI_FREEZE_ODDS` in `g_defs.h` | rebuild |
| Change the limits of the traffic (nodes, roads, route table) | `MAX_NODES`, `MAX_LINKS` in `workflow/formats/src/traffic.rs` (the editor follows them); `MAX_ROUTE_BYTES` in `compiler/roads.rs` | rebuild; compiler tests |
| Draw where cars drive, or pedestrians walk | the editor's Traffic and Walk tools; `<scene>.scene.traffic.bin`, `.walk.pgm` ([formats §4.1, §4.3](formats.md#43-traffic)) | rebuild |
| Tell an actor where to go | in data: `GoTo`, `Follow`, `FleeFrom`, `Stay`, `Wander`, `Attack` of an `npc_spawner`; in C: `e_ai_order` | `test_ai`, `test_logic` |
| Tune the police (heat of the crimes, levels, officers, weapons, times) | `g_police_crimes`, `g_police_levels` (`game/g_police.c`), `G_POLICE_*` (`g_police.h`); who they are: the pools `police`, `police_car` of `project.json`; their weapons: the roles `police_weapon` (levels 1 and 2) and `police_heavy_weapon` (level 3), objects of the pool `weapon` | rebuild, `test_police` |
| Read or set the wanted level in data | `!player`: input `SetWanted` (0 to 3), outputs `OnWanted0` to `OnWanted3`; ui value `wanted` | rebuild |
| Make a door, a gate that slides or turns | `func_door`, `func_door_rotating` on an object with solid volumes and a zone (`sliding_door` of `tests/assets/` is the example); motion and blocking: `door_update`, `door_held`, `doors_place` (`play/e_play_classes.c`); drawing: `r_cull_chunk_instances` (`render/e_render_cull.c`); reach for the PVS: `reach` (`compiler/map/instances.rs`) | rebuild, `test_features` |
| Put something to take in a scene (weapon, health, anything) | an `item_pickup` entity on an object: keys `weapon`, `ammo`, `health`, `radius`, `respawn`, output `OnTaken`; how it is taken: `pickup_update` (`play/e_play_classes.c`); what it gives: `g_weapon_on_event`, `g_logic_on_event` | rebuild, `test_features` |
| Give the player its first weapons | `item_pickup` entities under its spawn (it starts with none) | rebuild |
| Make a character attack, arm it | `Attack`, and the keys `weapon`, `ammo` of its `npc_spawner`; how it attacks: `e_walk_attack` (`play/e_ai_walk.c`); its handicap: `G_WPN_NPC_*` (`g_weapon.h`) | rebuild, `test_features` |
| Tune driving | `G_AI_CAR_*` in `g_defs.h`; constants of `e_ai_traffic.c` | rebuild, `test_ai` |
| Tune weapons (damage, fire rate, range, auto-aim cone, ammunition, name, impact) | `projects/TinyCity/profiles/*.weapon.json` (Project Settings > Objects, pool `weapon`, Edit profile; [formats §3.2](formats.md#32-profile-files)); `G_WPN_*` in `g_weapon.h` | rebuild, `test_weapon` |
| Add a weapon | an object (drawn in hand, grip at its origin) and a `.weapon.json` profile with a `text`, in the pool `weapon` of `project.json` (at most `G_MAX_WEAPONS`, 8); no C: the weapon menu lists the pool (`weapon_name_<k>`, `weapon_ammo_<k>`), pickups and spawners name it in their key `weapon` | rebuild |
| Change the auto-aim candidates, impacts and the weapon in hand | `G_WPN_LOS_TRIES`, `G_WPN_WALL_GAP`, `G_WPN_BODY_GAP`, `G_WPN_HAND_*`, `G_WPN_MAX_DRAWN` in `g_weapon.c` | rebuild, `test_weapon` |
| Change the respawn delay | `G_PLAYER_RESPAWN_TIME` in `game.h`; `g_spawn` in `game.c` | rebuild, `test_death` |
| Change health and death rules (all games) | `e_actor_damage`, `e_actor_kill`, `e_actor_revive`, `e_actors_tick` (`engine/play/e_actor.c`) | rebuild, `test_death` |

### Content and controls

| I want to… | Edit | Then |
|---|---|---|
| Make a lift | the owner's plan: a cutscene plays the ride (the lift as a cutscene actor), then a `trigger_teleport` or a scene change places the player at the arrival; there are no moving floors ([roadmap](../roadmap.md#not-planned-for-now)) | rebuild |
| Write or change a cutscene | `projects/TinyCity/cutscenes/<name>.cutscene.json` ([formats](formats.md#6-cutscene-file); `intro` and `talk` are the examples); start it with a `point_cutscene` entity | rebuild |
| React to a cutscene event, chain cutscenes | `cutscene_event` and `point_cutscene` entities in the scene file ([formats §9](formats.md#9-entities-classes-and-loadgroups)); in C, `g_cut_on_event`, `g_cut_on_end` | rebuild, `test_cutscene` |
| Change the title, the intro, what follows | `projects/TinyCity/gamestates/main.gamestate.json`, `story.gamestate.json`, the points of `projects/TinyCity/scenes/title.scene.json` ([ui](ui.md#the-demo)) | rebuild; `test_ui` (frozen copy: `intro_story`) |
| Change what the game does during a cutscene | `g_cutscene_play`, `g_cutscene_update` in `g_cutscene.c` | rebuild, `test_cutscene` |
| Change the cutscene buttons or the subtitle look | `E_CUTSCENE_BTN_*` in `engine/e_engine.h`; `E_SUBTITLE_*` in `engine/core/e_config.h` (box width also in `SUBTITLE_W`, `compiler/cutscene.rs`); drawing in `e_cut_draw_line` (`engine/play/e_cutscene.c`) | rebuild |
| Write a cutscene in C | the `e_cutscene` structs (`engine/e_assets.h`), `e_cutscene_play_data` and the loop documented above `e_cutscene_play` in `e_engine.h` | rebuild |
| Show a line of text while the game goes on (subtitles) | an overlay with a text widget `{@}`, then `{ "send": "ui/<panel>", "input": "Show", "param": "the line" }` in a gamestate ([ui](ui.md#subtitles-while-the-game-goes-on)); texts in parameters: `line` in `workflow/compiler/src/logic.rs`; the engine side: `ui_input`, `ui_format` (`engine/ui/e_ui.c`) | rebuild |
| Change or add a text | `texts` in `projects/TinyCity/project.json` ([formats](formats.md#7-text-and-subtitles)); in C, `e_text(data, DATA_TEXT_<NAME>)`; on an object, the instance prop `"text:<name>"` | rebuild (a character missing from the font stops the compiler) |
| Change the font, or add a character | `projects/TinyCity/fonts/default.png` (6×9 cells, white on black, 16 per row) and `font.chars` in `project.json`, in the same order | rebuild; `test_text`, the compiler's `the_font_and_the_texts_are_compiled_and_checked` |
| Change the HUD, the title or the weapon menu; add a menu | `projects/TinyCity/ui/*.ui.json`, in the editor ([ui](ui.md)) | rebuild |
| Show a number of the game in a panel | `ui_values` in `classes.json` (both `projects/TinyCity/` and `tests/assets/`), then `g_hud_values` in `game/g_hud.c` | rebuild |
| Change the debug information | `g_hud_debug` in `game/g_hud.c` | rebuild, `test_text` |
| Change how menus behave or are drawn | `ui/e_ui.c`; their buttons `E_UI_BTN_*` in `e_ui.h` | rebuild, `test_ui` |
| Change scene or play a cutscene from a gamestate | `point_changescene`, `point_cutscene` entities | rebuild, `test_ui` |
| Draw text or a box on screen | `e_draw_text`, `e_draw_rect`, `e_text_width` (`e_engine.h`), every frame from `g_update` | rebuild |
| Change the controls | `G_BTN_*` in `game.h`; `g_intent_from_input` in `game.c`; the desktop keys in `main.c`, NumWorks keys in `main_numworks.c`, Casio keys in `main_casio.c`; the controls comment of `game.h` | rebuild |
| Change how the NumWorks app quits on Home | `nw_leave` and the main loop in `main_numworks.c` (the emulator's side: `eadk_event_get` in `platform/numworks/emu/guest.c`); keep both rules of [devices](devices.md#leaving-with-home) | `numworks-emu-shots`, then on the calculator |
| Edit the city layout | placed objects, spawns and terrain materials in `projects/TinyCity/scenes/city.scene.json`; the grids `city.scene.{ground,heights,flags}.pgm`, by hand ([formats §4.1](formats.md#41-terrain)) or through the [generator](../workflow/test_assets_gen/README.md) | rebuild. Roads must stay straight, ≤ 8 cells wide, with rectangular junctions; `test_lamps_city` checks the street lamps |
| Put a scene's (0, 0) at the middle of its map | `origin` `"center"` in the scene file, or the scene's property in the editor ([formats §4](formats.md#4-scene-file)); the editor's offset: `map::origin` (`doc/map.rs`), the compiler's: `Origin::offset` (`formats/src/scene.rs`) | rebuild |
| Change the speed of the editor's camera, or how far it draws the terrain | the button by the camera view's name; its presets and limits: `SPEEDS`, `SPEED_RANGE`, `FLY_SPEED`, `DRAW_DISTANCE`, `DISTANCE_RANGE` in `workflow/editor/src/ui/views.rs` | — |
| Make the editor faster on big maps | blocks of terrain `BLOCK_CHUNKS` and culling `in_view` (`ui/map.rs`), picking `MapState::ground_hit`; the dev profile of the dependencies in `workflow/Cargo.toml` ([editor](editor.md)) | measure in `--screenshot` mode |
| Make water (a river, the sea) | flag `8` in `<scene>.scene.flags.pgm` ([formats §4.1](formats.md#41-terrain)), or the editor's texture tool with `water` checked; give the cells a blue material | rebuild |
| Change what water does | the test `e_world_in_water` (`world/e_world.c`) and `E_WATER_REACH` (`core/e_config.h`); drowning on foot in `e_play_actors` (`play/e_play.c`), `e_actor_drown` (`play/e_actor.c`); sinking at the end of `e_vehicle_step` (`play/e_vehicle.c`) | rebuild, `test_death` |
| Make a slope, a hill or a ramp | the corner heights in `<scene>.scene.heights.pgm` (twice the scene size, a 2×2 block `nw ne / sw se` per cell) | rebuild; at most 256 sloped cells per chunk |
| Add a 3D model (object) | `projects/TinyCity/objects/<name>.object.json` ([formats §5](formats.md#5-object-file)); its materials in `projects/TinyCity/materials/` ([formats §3.1](formats.md#31-material-file)). A thin model whose box looks wrong from afar needs an authored `far_mesh` | rebuild; use `DATA_PREFAB_<NAME>` (alphabetical: never hard-code indices) |
| Give an object walls, a floor, a bridge deck or an invisible collision | `volumes` in the object file (`solid` drawn and blocking, `collision` blocking only, `detail` drawn only; [formats §5.1](formats.md#51-volumes)) | rebuild |
| Save and load a game; add the game's state to a save | inputs `SaveGame`, `LoadGame` of the player, outputs `OnGameSaved`, `OnSaveFailed`, `OnGameLoaded`, `OnLoadFailed`, ui value `save` (`projects/TinyCity/classes.json`, `game/g_save.c`); the blob: `core/e_save.h`; the logic's part `logic/e_logic_save.c`, the panels' `e_ui_save_part` (`ui/e_ui.c`), the game's `g_sv_part` ([logic](logic.md#saving)) | rebuild, `test_save` |
| Change where a save is stored | the hooks `e_platform_save_write` / `_read`: `main.c` (`--save`), `main_numworks.c` with `platform/numworks/nw_storage.h` (device `storage/nw_storage.c`, after Epsilon's sources, `test_nw_storage`; host `sim/storage_sim.c`, emulator `emu/guest.c`) and the script's text `platform/common/save_text.h` (`test_save_text`), `platform/casio/casio_platform.c` | rebuild |
| React to the player on foot, driving, or driving one car; show where to go | keys `activator` and `vehicle` of `trigger_multiple` and `trigger_once`; the filter: `logic_lets_in` (`logic/e_logic.c`), told by `e_play_set_activator` (`play/e_play_classes.c`); the marker: a `prop_dynamic` on `projects/TinyCity/objects/marker.object.json` ([logic](logic.md#showing-where-to-go)) | rebuild, `test_features` |
| Add a zone and react to it in C | a `zone` volume with a `tag`, `props` on the instance; `e_world_zones_at` (`DATA_TAG_*`), `e_world_prop` (`DATA_PROP_*`), `e_world_instance` | rebuild |
| Add an interior or another scene, and a door | a new `projects/TinyCity/scenes/<name>.scene.json` (and grids, a `camera` distance for small rooms), in `scenes` of `project.json`; a door is an entity of class `trigger_changescene` on an object with a zone (`door_room` in `tests/assets/scenes/test.scene.json`). The switch: `g_scene_switch` in `game.c` | rebuild; `test_scenes` |
| Make objects react to each other, add a trigger, a button, a timer, a spawner | `class`, `outputs` in the scene's `entities` ([formats §9](formats.md#9-entities-classes-and-loadgroups), [logic](logic.md)) | rebuild |
| Make content come and go | a loadgroup, `projects/TinyCity/scenes/<scene>.<name>.group.json` | rebuild, `test_logic` |
| Write a mission, a story, any sequence | `projects/TinyCity/gamestates/<name>.gamestate.json` ([formats §10](formats.md#10-gamestates); `story`, and `mission_01` in `tests/assets/`), started by `gamestates` of the project | rebuild, `test_logic` |
| Add an entity class to the game | `projects/TinyCity/classes.json`, then `g_lg_input`, `g_lg_event` in `game/g_logic.c` | rebuild |
| Add an entity class to the engine | `compiler/classes.json`, the `E_CLASS_*`, `E_IN_*`, `E_OUT_*`, `E_KEY_*` of `e_assets.h`, then `logic/e_logic.c` or `play/e_play_classes.c` | rebuild, `test_logic` |
| Show something of the current gamestate | `state_data` in `classes.json`; `e_logic_state_data`; the demo: `g_logic_objective`, `g_hud_values` | rebuild |
| Change the limits of the logic | `E_MAX_ENTS`… in `e_config.h` and the same in `compiler/logic.rs` (asserted) | rebuild, `test_logic` |
| Tilt an object | placed: `pitch`, `roll` on the instance; moving: `e_draw_prefab_rot` | rebuild; `test_rendering` (`tilted_objects`) |
| Make or change a limbed character | `character` in the object file ([formats §5.5](formats.md#55-characters); `player`, `pedestrian`, `officer` of `projects/TinyCity/objects/` are the examples, 10 parts with elbows and knees); the animation names and speeds an actor uses: its `e_actor_type` (`g_defs.c`) | rebuild; `test_limbs` |
| Give an object distant sprites, change its levels of detail | `impostor`, `lod`, `far_mesh` in the object file ([formats §5.3](formats.md#53-lod)) | rebuild; `test_limbs` |
| Change the corpse, weapon, impact or lamp models | `corpse`, `pistol`, `impact`, `streetlamp` in `projects/TinyCity/objects/` (origin where the game places them, front towards −Z); a weapon's impact: `impact` of its profile | rebuild |
| Add or change a material | `projects/TinyCity/materials/<name>.material.json`: `color` or `texture` ([formats §3.1](formats.md#31-material-file)) | rebuild |
| Make a material unlit or unfogged | `"unlit": true` / `"no_fog": true` in its `.material.json` | rebuild |
| Add a ground type | a material file, then its name in `terrain.materials` of the scene | rebuild; the macro is `DATA_GROUND_<NAME>` |
| Change the textures | `projects/TinyCity/textures/*.png` by hand, or `workflow/test_assets_gen/src/textures.rs` then the generator | rebuild |

### The engine

| I want to… | Edit | Then |
|---|---|---|
| Change the heap size | `E_HEAP_SIZE` in `core/e_config.h` | NumWorks has ~149 KB in all: build `numworks-size` |
| Change per-frame buffer limits | `E_MAX_VERTS`, `E_MAX_TRIS`, `E_MAX_BIN_ENTRIES`, `E_MAX_INSTANCES_VISIBLE` in `e_config.h` | `bench_city` prints the maxima; `test_city` |
| Change the dynamic objects per frame | `E_MAX_DYNAMIC` in `e_config.h` (28 B each) | check the game's static assert, `numworks-size` |
| Speed up the renderer | culling `render/e_render_cull.c`, grid and meshes `e_render_grid.h` / `e_render_mesh.h`, emission and clipping `e_render_emit.h`, setup cache and bands `e_render_bands.c`, fills `e_raster_fill.c`, setups `e_raster_setup.c` | `bench_city` (hashes must not change), `test_raster_city`, the emulator, TinyBench |
| Change what blocks movement | `e_world_move.c` (`scan_footprint`, `floor_below`, `ceiling_above`, `cell_top_over`) | `test_world` |
| Change the raycast | `e_world_raycast.c` (`grid_raycast`, `vol_ray`) | `test_world`, `test_game` |
| Change pedestrian or driver behaviour | `play/e_ai_walk.c`, what frightens `play/e_ai_threat.c`, pathfinding `play/e_ai_path.c`; `play/e_ai_traffic.c` (what drivers see `e_traffic_look`, turns `e_traffic_turns`, routes `e_traffic_next`); spawner, alerts, orders `play/e_ai.c`; limits `E_AI_*` of `e_config.h` and `e_ai_internal.h` | `test_ai`, `test_bends`, `test_play` |
| Add an engine setting a game tunes | the module's config struct (`e_actor_type`, `e_ai_config`…), then the demo's values in `g_defs.h` / `g_defs.c` | `test_play` |
| Add an event | the `E_PLAY_*` enum in `play/e_play.h`, the `e_play__emit` call, the listeners | `test_play` |
| Add a field to the data format | `engine/e_assets.h` **and** the field tables in `compiler/emit_c/layout.rs`, the emitter (`compiler/emit_c/`), the IR (`compiler/ir/`), the source schema (`workflow/formats/src/`); bump `E_ASSETS_VERSION` and `ASSETS_VERSION` (`compiler/emit_c.rs`) | rebuild; compiler tests; update [formats](formats.md) |
| Add an engine module | `src/engine/<dir>/e_<name>.c/.h` (globbed; header names are unique); expose it through `e_engine.h` or `e_play.h` only if a game needs it | add `tests/test_<name>.c`; update this guide |
| Add a game module | `src/game/g_<name>.c/.h`; include its header from `game.h`; list the `.c` in `tests/game_unity.h`; prefix file-local names `g_<abbr>_` | rebuild |
| Make the NumWorks emulator match the calculator | `nw_timing_defaults` in `platform/numworks/emu/timing.c`; try values first with the `NW_*` variables | `numworks-emu-shots` |

### Draw distance

To change only how far one sees through the haze, edit the scene's fog: geometry is still
processed up to the draw distance.

To change the distance itself (`D`, in metres):

| Where | What |
|---|---|
| `E_DRAW_DISTANCE` in `engine/core/e_config.h` | the far plane; `E_FOG_START` (12 m) must stay below it |
| `DRAW_DISTANCE_M` in `workflow/formats/src/lib.rs` | the same value (PVS and file checks; the default fog end and `lod` use it) |
| `scenes/*.scene.json`, `objects/*.object.json`, in `projects/TinyCity/` and `tests/assets/` | `environment.fog.end` and the third `lod` value ≤ `D`, each `lod` list never decreasing; set them to `D` to avoid pop-out (the street lamp's second value too: `test_lamps_city` expects it) |
| `workflow/formats/src/object.rs` | `default_lod` is `[16, 24, D]`: below 24 m, lower the first two for objects without `lod` |
| `G_AI_SPAWN_MIN_DIST` in `g_defs.h` | 18 m; must stay below `G_AI_SPAWN_MAX_DIST` (`D` − 2 m) |
| `projects/TinyCity/profiles/*.weapon.json` | `range` (pistol 20 m; the tests' rifle 26 m): keep them ≤ `D` |
| Tests that write 26 | `tests/test_weapon.c` (range check, test prefab LODs), `tests/test_rendering.c` (`fog_range_comes_from_the_game_data`), `workflow/compiler/tests/sample_assets.rs` (fog and lamp distances) |

**Upper limit:** `D` ≤ 32 m × 9/11 ≈ **26.18 m** with the 3×3 chunk window (static assert at
the end of `e_config.h`).

**The far view** (52 m, 5×5 chunks; at most 64 m × 9/11 ≈ 52.4 m):

| To | Use |
|---|---|
| Leave it out, compile it, start with it | the CMake option `E_FAR_VIEW` = `OFF`, `ON` (default, off at start), `START` |
| Switch it in the game | SELECT menu, "Vue lointaine" (`projects/TinyCity/ui/weapons.ui.json`): input `ToggleFarView` of the player (`g_logic.c`), ui value `far_view` (`g_hud.c`; -1: not compiled) |
| Switch it in C | `e_set_far_view`, `e_far_view` (`e_engine.h`) |
| Change its distance | `E_FAR_SCALE`, `E_FAR_CHUNKS_SIDE` in `core/e_config.h` and `FAR_DISTANCE_M`, `FAR_CHUNKS_SIDE` in `compiler/ir.rs` |

## 2. Engine (`src/engine/`)

| File | Role | Key entry points |
|---|---|---|
| `e_engine.h`, `e_engine.c` | public API, update and render, scenes, stats, cutscene entry points | `e_init`, `e_set_scene`, `e_update`, `e_render`, `e_render_to`, `e_draw_prefab`(`_anim`, `_rot`), `e_draw_text`, `e_draw_rect`, `e_engine_world`, `e_engine_camera`, `e_get_stats` |
| `e_assets.h` | data contract with the compiler (`E_ASSETS_VERSION`) | `e_game_data`, `e_palette_row` |
| `core/e_types.h` | `e_fx`, `e_angle`, `e_color`, compiler macros | `e_fxmul`, `e_fxdiv`, `E_FX`, `E_FX_FRAC`, `E_ANGLE_DEG`, `E_ASSERT`, `E_STATIC_ASSERT` |
| `core/e_config.h` | **every limit and budget** | |
| `core/e_math.h`, `e_math.c` | vectors, matrices, sine, `e_atan2`, `e_recip`, `e_fxsqrt`; the look-up tables | |
| `core/e_memory.*` | heap, arenas, pools, statistics | `e_mem_persistent`, `e_mem_frame`, `E_ARENA_NEW`, `e_mem_get_stats` |
| `core/e_hooks.c` | weak default platform hooks | `e_platform_time_us`, `e_assert_fail`, `e_platform_save_write`, `e_platform_save_read` |
| `core/e_save.h`, `e_save.c` | the blob of a saved game: header, parts, CRC | `e_save_write`, `e_save_check`, `e_save_load`, `e_save_size` |
| `world/e_world.h`, `e_world.c` | cells, slopes, instances, props, active chunks | `e_world_cell_at`, `e_world_slope_at`, `e_slope_eval`, `e_world_instance`, `e_world_prop`, `e_world_update_active` |
| `world/e_world_volume.c` | volumes and zones | `e_world_zones_at`, `e_vplane_eval` |
| `world/e_world_move.c` | heights and box movement | `e_world_move_box`, `e_world_height_at`, `e_world_floor_under`, `e_world_floor_at` |
| `world/e_world_raycast.c` | segment against cells and volumes | `e_world_raycast` |
| `world/e_roads.*` | road graph queries | `e_road_nearest_lane`, `e_road_next_lane`, `e_road_lane_towards`, `e_road_lane_point`, `e_road_turn` |
| `render/e_camera.*` | camera, view, projection, frustum | `e_camera_look_at`, `e_camera_follow`, `e_view_setup` |
| `render/e_rendering.h`, `.c` | renderer object, dynamic queue, frame stages (pipeline description) | `e_renderer_init`, `e_renderer_frame`, `e_renderer_submit*`, `r_fog_setup` |
| `render/e_render_cull.c` | visible chunks, PVS, levels of detail | `e_render_cull`, `r_cull_instance`, `r_depth` |
| `render/e_render_transform.c` + `e_render_emit.h`, `e_render_grid.h`, `e_render_mesh.h` | triangles: emission and planes, grid, meshes, boxes, characters, sprites | `r_emit`, `r_store_clipped`, `r_grid_chunk`, `r_grid_slope`, `r_mesh`, `r_parts`, `r_sprite` |
| `render/e_render_clip.c` | near-plane clipper | `e_clip_near` |
| `render/e_render_bands.c` | binning, setup cache, band loop | `e_render_bin`, `r_draw`, `e_render_draw_bands` |
| `render/e_raster.h`, `e_raster*.c` | band rasterizer: clears, setup, fills, guard-band clip | `e_raster_prep*`, `e_raster_draw_*`, `e_raster_tri_*`, `e_raster_clip_guard`; profile `e_raster_profile` (`E_PROFILE_RASTER`) |
| `render/e_text.*` | 2D layer and text | `e_overlay_text`, `e_overlay_draw`, `e_text_width`, `e_text` |
| `render/e_anim.*` | character posing, sprite choice | `e_character_anim`, `e_anim_pose`, `e_anim_sprite_cell` |
| `play/e_play.h`, `e_play.c` | frame order, events, camera targets | `e_play_update`, `e_play_set_listener`, `e_play_draw`, `e_play_reset`, `e_play_camera_target` |
| `play/e_actor.*` | actors | `e_actors_init`, `e_actor_spawn`, `e_actor_step`, `e_actor_damage`, `e_actor_set_player`, `e_actors_draw` |
| `play/e_vehicle.*` | vehicles | `e_vehicles_init`, `e_vehicle_spawn`, `e_vehicle_step`, `e_vehicle_try_enter`, `e_vehicle_exit` |
| `play/e_ai.h`, `e_ai.c`, `e_ai_walk.c`, `e_ai_threat.c`, `e_ai_path.c`, `e_ai_traffic.c` | spawner, alerts and orders, walkers, threats, paths, drivers | `e_ai_init`, `e_ai_traffic_init`, `e_ai_update`, `e_ai_think`, `e_ai_drive`, `e_ai_alert`, `e_ai_order` |
| `play/e_game_camera.*` | follow and free cameras | `e_follow_cam_update`, `e_fly_cam_update` |
| `play/e_cutscene.*` | cutscene player (public API in `e_engine.h`) | `e_cut_step`, `e_cut_camera_apply`, `e_cut_draw` |
| `logic/e_logic.h`, `e_logic.c` | entities, messages, loadgroups, zones | `e_logic_init`, `e_logic_start`, `e_logic_update`, `e_logic_use`, `e_logic_fire`, `e_logic_send`, `e_logic_set_activator` |
| `logic/e_logic_save.c` | the logic's part of a saved game | `e_logic_save_part` |
| `logic/e_gamestate.c` | state machines | `gs_do`, `gs_rules`, `e_logic_state_data` |
| `ui/e_ui.*` | panels: menus, overlays, focus, drawing ([ui](ui.md)) | `e_ui_classes`, `e_ui_update`, `e_ui_draw`, `e_ui_set`, `e_ui_show` |
| `play/e_play_classes.*` | the player's, spawners' and triggers' classes | `e_play_classes`, `e_play_spawned` |
| `play/*_internal.h`, `e_play_math.h` | shared private layouts and helpers | `e_play__emit` |

## 3. Game (`src/game/`)

| File | Role | Key entry points |
|---|---|---|
| `game.h` | **frame order**, controls, `g_state`, button bindings | read its header comment first |
| `game.c` | `g_init`, `g_update`, controls, respawn, scenes, cameras | `g_intent_from_input`, `g_scene_switch`, `g_place`, `g_set_player` |
| `g_defs.*` | types, pools, AI, traffic and camera settings, intent bits | `g_actors_config`, `g_vehicles_config`, `g_ai_config`, `g_traffic_config`, `g_camera_config` |
| `g_weapon.*` | the weapons of the pool `weapon` (`g_wpn_defs` from `DATA_POOL_WEAPON`) | `g_weapon_count`, `g_weapon_get_def`, `g_weapon_of_prefab`, `g_weapon_update`, `g_weapon_fire`, `g_weapon_give`, `g_weapon_next`, `g_weapon_select`, `g_weapon_draw` |
| `g_hud.*` | the values of the panels, debug information | `g_hud_update`, `g_hud_draw` |
| `g_cutscene.*` | the game around a cutscene | `g_cutscene_play`, `g_cutscene_update` |
| `g_police.*` | the crimes, the wanted level, the officers | `g_police_crime`, `g_police_update`, `g_police_set_wanted` |
| `g_save.*` | saving and loading: the game's part (the player), the inputs | `g_save_ask`, `g_save_update`, `g_save_exists`, `g_save_config` |
| `g_logic.*` | the game's entity classes, the objective | `g_logic_update`, `g_logic_arrived`, `g_logic_use`, `g_logic_objective` |

## 4. Host tools (`workflow/`)

The asset compiler (`workflow/compiler/`):

| File | Role |
|---|---|
| `main.rs` | command line |
| `lib.rs` | the three stages: load (`source`, the crate `formats`), compile (`compile`), emit (`emit_c`); `write_outputs` |
| `compile.rs`, `compile/scenes.rs` | the pipeline and its order; warnings |
| `map.rs`, `map/` | cells and slopes (`terrain.rs`, steep limit), instances, props, volumes |
| `prefab.rs`, `prefab/` | objects: triangles, meshes and boxes, characters, impostors and their software renderer |
| `library.rs`, `texture.rs`, `font.rs`, `light.rs`, `cutscene.rs`, `geometry.rs`, `color.rs` | materials and textures, PNGs, the font and texts, the sun, cutscene tracks, helpers |
| `roads.rs` | road graph: lanes, exits, routes, lists of the chunks |
| `pvs.rs`, `pvs/` | visibility sets |
| `palette.rs` | shared palette and shade tables |
| `logic.rs`, `classes.json`, `emit_c/logic.rs` | entities and gamestates: names to indices, checks |
| `ui.rs`, `emit_c/ui.rs` | panels, their texts, navigation and images |
| `ir.rs`, `ir/` | intermediate representation and the constants shared with the engine |
| `emit_c.rs`, `emit_c/` | `data.c` and `data.h`; C struct layouts (`layout.rs`), `ASSETS_VERSION` |
| `report.rs` | the `--report` table and budget checks |
| `../tests/sample_assets.rs` | integration tests on `tests/assets/` and the error paths |
| `../tests/round_trip.rs` | every file read and written back compiles to the same C |

The source formats (`workflow/formats/src/`), shared by the compiler and the editor:

| File | Role |
|---|---|
| `lib.rs` | `Sources` (a whole project, for the compiler), `Options` and `StartAt` (another start), the limits shared with the engine |
| `project.rs`, `material.rs`, `scene.rs`, `object.rs`, `volume.rs`, `character.rs`, `cutscene.rs`, `logic.rs`, `ui.rs` | the types, readers and per-file checks. `ProjectFile`, `SceneFile`, `GroupFile` are the files as written; `Project` (checked) and `Scene` (with its groups and grids) are what the compiler uses |
| `terrain.rs`, `pgm.rs` | the terrain grids, read and written |
| `write.rs` | the canonical layout of the written files; saving in one step |
| `file.rs` | JSON, names, scanning one folder |
| `tree.rs` | the files in any folder of the assets, `folder.json` |
| `errors.rs` | several errors in one: **a new pass collects its errors with it** |

To add a key to a file: the type (with `skip_serializing_if` for a default), the checks next to
it, the compiler pass, [formats](formats.md).

The editor (`workflow/editor/src/`, [editor.md](editor.md)):

| File | Role |
|---|---|
| `main.rs` | command line |
| `app.rs` | the window, its events, the keys read by their place |
| `gfx.rs` | the GPU device, one frame of the interface, `--screenshot`, the font |
| `doc/mod.rs` | the open documents, the type of each file, changes made by other programs |
| `doc/content.rs`, `doc/history.rs` | what a file holds, reading and saving it; undo and redo |
| `doc/project.rs` | the open project, the list of its assets |
| `doc/refs.rs` | which names a file uses: **a new key that names an asset goes here** |
| `doc/map.rs` | the operations on a scene: move, turn, add, copy, loadgroups, resize |
| `doc/terrain.rs` | the displacement brush, painting cells, steep cells |
| `doc/object.rs` | modelling: blocks, cutting, vertices, faces, texture mapping, collisions |
| `doc/files.rs` | create, duplicate, rename, move, delete, import; folders; new projects |
| `ui/project.rs` | the Project Settings tab |
| `ui/material.rs` | the tab of a material |
| `doc/panel.rs`, `ui/panel.rs` | the widgets of a panel: what they cover, the operations; its tab, its Tool and Properties windows |
| `check/mod.rs`, `check/run.rs` | the background check with the compiler; building and running the game |
| `settings.rs` | the recent projects |
| `geom/camera.rs`, `geom/grid.rs` | view cameras (axes of each view, zoom, pan, look), grid steps and lines |
| `geom/mesh.rs`, `geom/pick.rs` | the triangles of objects and terrain (same as the compiler's, tested); rays and boxes |
| `view/` | the `wgpu` renderer of the views |
| `ui/mod.rs` | `Editor`, the state of the program; the tests that simulate the mouse and the keys |
| `ui/actions.rs`, `ui/dialogs.rs` | what menus, shortcuts and dialogs do; the dialogs |
| `ui/menu.rs` | **the menus** as data (`Editor::menu_model`): items, shortcuts, what each does (`menu_action`) |
| `menu_bar.rs` | the system's menu bar on macOS, built from `menu_model`; `app.rs` gives it the events and hands Cmd+C… back to text fields |
| `ui/shell.rs`, `ui/docking.rs` | the menu bar in the window (Run buttons), windows of the documents and around them (`Panel`), status bar; where they dock at first |
| `ui/views.rs`, `ui/style.rs` | the four views; colours and spacing |
| `ui/map.rs`, `ui/sidebar.rs` | what the views show of a scene, the selection, **the tools**; tool bar, class to place, LoadGroups |
| `doc/cutscene.rs`, `ui/cinematic.rs` | cutscenes: tracks, sampling, **what the compiler refuses**; the Cinematic window and what the views show |
| `doc/animation.rs`, `ui/animation.rs` | animations of characters: poses, keys; the Animation window |
| `ui/timeline.rs` | the time line both windows use |
| `doc/gamestate.rs`, `ui/gamestate.rs` | a main gamestate with those it runs; their editor, **what the compiler refuses** (`problems`) |
| `icons/boxicons.ttf`, `icon` in `ui/sidebar.rs` | the icons (Boxicons 2.1.4, in the binary), the character of each tool |
| `doc/shapes.rs` | **the blocks of a map and the zones**: one object in the world the object tools edit, written back to each |
| `ui/object.rs`, `ui/object_panel.rs`, `ui/object_forms.rs` | the tools of the object editor, its Tool window, its properties |
| `ui/terrain.rs` | the displacement and painting tools, their panels |
| `ui/properties.rs` | the properties of entities, spawns and maps: **a new type of key goes in `typed`** |
| `ui/dock.rs`, `ui/texture.rs` | content browser, problems, console; the texture viewer |
| `.github/workflows/editor.yml` | builds and tests it on macOS, Windows and Linux |

The test asset generator: [workflow/test_assets_gen](../workflow/test_assets_gen/README.md).
A new tool is a new folder of `workflow/` added to `members` in `workflow/Cargo.toml`.

## 5. Build and platforms

| File | Role |
|---|---|
| `CMakeLists.txt`, `CMakePresets.json` | targets, options, presets |
| `cmake/Quart16Targets.cmake` | compile settings, calculator linking |
| `cmake/Quart16Assets.cmake`, `workflow/CMakeLists.txt` | asset compilation, building the compiler |
| `cmake/Quart16{Desktop,NumWorks,NumWorksEmulator,NumWorksHost,NumWorksRuns,Casio}.cmake`, `cmake/toolchains/` | one module per platform |
| `main.c` | desktop (raylib) |
| `main_numworks.c`, `platform/numworks/` | NumWorks app; `emu/` N0120 emulator, `sim/` EADK on raylib |
| `main_casio.c`, `platform/casio/` | Casio add-in (`casio_platform.c`: clock, CPU speed, VRAM bands), TinyBench (`tinybench.c`), icons |
| `platform/common/` | code shared by the calculator front-ends |
| `.vscode/` | editor configuration |

## 6. Tests (`tests/`)

| Test | Covers |
|---|---|
| `test_types`, `test_math`, `test_memory`, `test_raster`, `test_world`, `test_camera`, `test_roads` | one engine module each |
| `test_rendering` | the pipeline, fog, slopes without holes, tilted objects, RAM independent of the map |
| `test_raster_city` | cached, uncached and reference raster paths give byte-identical city frames; band targets |
| `test_play` | the gameplay modules with a game of its own: module costs, init refusals, events, types, hooks, cameras, a living world |
| `test_city`, `test_roads_city` | the big map: PVS, streaming, drive, roof camera, intro, lanes |
| `test_scenes` | scene table, `e_set_scene`, both doors |
| `test_cutscene` | the cutscene player and the game's side |
| `test_logic` | the logic module alone, then the demo's entities, loadgroups and gamestates |
| `test_ui` | menus, focus, overlays, drawing; title, intro and city by gamestates alone; "Continuer" |
| `test_save` | the blob, a damaged or foreign save, a game loaded where it was saved (small map) |
| `test_nw_storage` | the NumWorks storage records on an Epsilon-like object: garbage after the records, Epsilon's cache, the user's scripts kept |
| `test_save_text` | the NumWorks save script: SHA-256, the token against Python's, every length, changes refused |
| `test_text` | 2D layer against a reference painted from the font, HUD |
| `test_limbs` | characters, impostors, animations |
| `test_game`, `test_character` | player, cameras, actor pool, player switching |
| `test_vehicle`, `test_vehicle_city` | car physics, collisions, entering and leaving |
| `test_ai` | pedestrians, threats, orders, drivers, spawner on the city |
| `test_features` | on the map `features`: attacks, items, doors, the wanted level in a gamestate |
| `test_police` | crimes, levels, officers on the city |
| `test_long_vehicles` | trucks and buses in the traffic and at the wheel, with a game of its own |
| `test_bends` | the traffic on roads of any angle |
| `test_weapon` | weapons: fire rate, auto-aim, walls, impacts |
| `test_death`, `test_death_city` | deaths, crushing, alerts, respawn; a long run in the city |
| `test_lamps_city` | street lamp placement, unlit light, props |
| `check_no_float.cmake` | `no_float_in_src` |
| `check_logic_layer.cmake` | `logic_knows_no_gameplay`: what `engine/logic/` may include |
| `bench_city.c`, `bench_raster.c` | benchmarks, not tests |

Helpers: `e_test.h` (framework, `E_TEST_GAME_STUBS`), `game_unity.h` (the whole game in one
test), `e_ai_set_enabled(e, 0)` (keeps the spawner out of tests that check pool indices),
`city/data.c`, `small/data.c` and `features/data.c`, from `tests/assets/` (one executable cannot include both).
