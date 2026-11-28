# tinyengine: where to change what

Use this map to go straight to the right file. **Read CLAUDE.md first** for the rules and
conventions, and use this guide for locations. Every merged task updates it: a row that no
longer matches the code is a bug.

Each `.h` file opens with a comment that explains its module: read that before the `.c`.

## 1. Frequent changes, by goal

### Tuning

| I want to… | Edit | Then |
|---|---|---|
| Change the fog (start, end, colour, off) | `environment.fog` in `assets/scenes/city.scene.json` | regenerate `data.c` (§4) |
| Change the sky colour | `environment.sky` in the scene file | regenerate |
| Change the sun or the ambient light | `sun` in `assets/project.json` | regenerate |
| Move the player spawn point | `spawns.start` in `assets/scenes/city.scene.json` (`yaw` in degrees counter-clockwise, 0 = north); `start` in `assets/project.json` names the scene and the spawn | regenerate |
| Change player walk/run/jump speeds | `G_WALK_SPEED`, `G_RUN_FACTOR`, `G_JUMP_SPEED`… in `g_character.h` | rebuild |
| Change the follow camera | `G_CAM_*` in `game.h` (on foot), `G_VEH_CAM_*` in `g_vehicle.h` (driving) | rebuild |
| Tune car handling | `G_VEH_MAX_SPEED`, `G_VEH_ACCEL`, `G_VEH_BRAKE`, `G_VEH_TURN_RADIUS`… in `g_vehicle.h` | rebuild |
| Change how many pedestrians or cars appear, and where | `G_AI_PEDESTRIANS`, `G_AI_CARS`, `G_AI_SPAWN_*`, `G_AI_DESPAWN_DIST`, `G_AI_HIDDEN_LIMIT` in `g_ai.h` | rebuild |
| Tune how long corpses stay | `G_AI_CORPSE_TIME`, `G_AI_CORPSE_HIDDEN_LIMIT` in `g_ai.h` | rebuild |
| Tune who flees and for how long after a death, a hit or a shot | `G_AI_DEATH_ALARM_RADIUS`, `G_AI_CRASH_ALARM_RADIUS`, `G_AI_ALERT_FLEE_TIME` in `g_ai.h`; `G_WPN_ALARM_RADIUS` in `g_weapon.h` for shots | rebuild |
| Tune when a car hurts or kills a pedestrian | `G_VEH_CRUSH_SPEED` (3 m/s), `G_VEH_CRUSH_KILL_SPEED` (6 m/s), `G_VEH_CRUSH_DAMAGE` in `g_vehicle.h`; logic in `g_veh_crush` (`g_vehicle.c`) | rebuild, `test_death` |
| Change the pool sizes (characters, cars) | `G_MAX_CHARACTERS` in `g_character.h`, `G_MAX_VEHICLES` in `g_vehicle.h` | check `E_MAX_DYNAMIC` (`src/e_config.h`), the 1.5 KB assert in `game.c`, and `make -f Makefile.numworks size` (RAM) |
| Tune weapons (damage, fire rate, range, auto-aim cone, ammo) | `g_wpn_defs` in `g_weapon.c` (one commented row per weapon: damage, period in 1/64 s ticks, max_ammo, range, aim_cone); `G_WPN_MUZZLE_Y`, `G_WPN_ALARM_RADIUS`, `G_WPN_MAX_IMPACTS`, `G_WPN_IMPACT_TIME`, `G_WPN_START_*_AMMO` in `g_weapon.h` | rebuild, run `test_weapon` |
| Change the auto-aim candidates, or where impacts and the weapon in hand sit | `G_WPN_LOS_TRIES`, `G_WPN_WALL_GAP`, `G_WPN_BODY_GAP`, `G_WPN_HAND_RIGHT`/`_FORWARD`, `G_WPN_MAX_DRAWN` in `g_weapon.c` | rebuild, `test_weapon` |
| Change health and death rules, or the respawn delay | `G_CHAR_MAX_HEALTH` in `g_character.h`; `g_character_damage`, `g_character_kill` (ejects a dead driver, lays the body down), `g_character_revive`, `g_characters_tick` (dead_time) in `g_character.c`; `G_PLAYER_RESPAWN_TIME` in `game.h`, the respawn flow in step 2 of `g_update` and `g_spawn` (`game.c`) | rebuild, `test_death` |
| Change the camera on a dead player | `G_CAM_DEAD_FOCUS` in `game.h` | rebuild |

### Content and controls

| I want to… | Edit | Then |
|---|---|---|
| Write or change a cutscene | `assets/cutscenes/<name>.cutscene.json` (`docs/formats.md` §6; the intro and `talk` are the examples); start it with `g_cutscene_play(e, DATA_CUTSCENE_<NAME>)` | regenerate |
| React to a cutscene event, chain cutscenes | `g_cut_on_event`, `g_cut_on_end` in `g_cutscene.c` (`DATA_EVENT_<NAME>`) | rebuild, `test_cutscene` |
| Change or remove the intro | `start.cutscene` in `assets/project.json`, `assets/cutscenes/intro.cutscene.json` | regenerate; `test_city` (`the_city_starts_with_its_intro`) |
| Change what the game does during a cutscene (freeze, cleanup, what is drawn) | `g_cutscene_play`, `g_cutscene_update` in `g_cutscene.c`; `g_ai_clear` in `g_ai.c` | rebuild, `test_cutscene` |
| Change the cutscene buttons or the subtitle look | `E_CUTSCENE_BTN_*` in `src/e_engine.h`; `E_SUBTITLE_*` in `src/e_config.h` (box margins also in `SUBTITLE_W`, `compiler/src/cutscene.rs`); drawing in `e_cut_draw_line` (`src/e_cutscene.c`) | rebuild |
| Write a cutscene in C, or use cutscenes in another game | the `e_cutscene` structs (`src/e_assets.h`), `e_cutscene_play_data` and the loop documented above `e_cutscene_play` in `src/e_engine.h` | rebuild |
| Change or add a text of the game | `texts` in `assets/project.json` (`docs/formats.md` §7); in C, `e_text(data, DATA_TEXT_<NAME>)`; on an object, the instance prop `"text:<name>"` | regenerate (a character missing from the font stops the compiler) |
| Change the font, or add a character | `assets/fonts/default.png` (6×9 cells, white on black, 16 per row) and `font.chars` in `assets/project.json`, in the same order | regenerate; `test_text`, `the_font_and_the_texts_are_compiled_and_checked` count the glyphs |
| Change the HUD (what it shows, where, colours) | `g_hud.c` (`g_hud_player`, `g_hud_debug`), `G_HUD_*` in `g_hud.h` | rebuild, `test_text` |
| Draw text or a box on screen | `e_draw_text`, `e_draw_rect`, `e_text_width` (`src/e_engine.h`), every frame from `g_update`; limits `E_MAX_OVERLAY_*` in `src/e_config.h` | rebuild |
| Make a slope, a hill or a ramp in the terrain | the corner heights in `assets/scenes/<name>.scene.heights.pgm`, a binary PGM (`P5`) twice the scene size: each cell is a 2×2 block `nw ne / sw se` (`docs/formats.md` §4.1; any image tool can edit it). Drawn by `r_grid_slope` and `r_grid_side_slope` in `src/e_rendering.c`, walked on through `src/e_world.c` (`e_slope_eval`, `cell_top_over`); the 45° limit is `CELL_STEEP` in `compiler/src/scene.rs` | regenerate; at most 256 sloped cells per chunk |
| Give an object walls, a floor, a bridge deck or an invisible collision | `volumes` in `assets/objects/<name>.object.json` (`solid` drawn and blocking, `collision` blocking only, `detail` drawn only; `docs/formats.md` §5.1). Compiler: `VolumeDef::check`, `volume_triangles` (`compiler/src/object.rs`), world placement and chunk lists in `build_map` (`compiler/src/scene.rs`). Engine: `scan_footprint`, `floor_below`, `ceiling_above`, `vol_ray` in `src/e_world.c` | regenerate |
| Add a zone (shop, door) and react to it in C | a `zone` volume with a `tag` in the object, `props` on the instance in the scene (integers, `"scene:<name>"`, `"spawn:<name>"`); in C, `e_world_zones_at` (tag `DATA_TAG_<TAG>`, instance), `e_world_prop(w, instance, DATA_PROP_<KEY>, &v)`, `e_world_instance` | regenerate |
| Add an interior or another scene, and a door to it | a new `assets/scenes/<name>.scene.json` (+ its PGM grids, a `camera` distance for small rooms), its name in `scenes` of `assets/project.json`; a door is an instance of an object with a `zone` tagged `door` and the props `"to_scene": "scene:<name>"`, `"to_spawn": "spawn:<spawn>"` (see `objects/door.object.json`, `test.scene.json`). The switch: `g_scene_switch` and `g_door` in `game.c` (what is kept), `e_set_scene` in `src/e_engine.c` | regenerate; `test_scenes` |
| Tilt an object (pitch, roll) | placed: `"pitch"`, `"roll"` in degrees on the instance in the scene; moving: `e_draw_prefab_rot` (`src/e_engine.h`). Renderer: `r_cull_instance`, `r_mesh` (`tilted` path) in `src/e_rendering.c` | regenerate; `test_rendering` (`tilted_objects`) |
| Make or change a limbed character, its parts or animations | `character` in `assets/objects/<name>.object.json` (`docs/formats.md` §5.5; the player and pedestrian files are the examples). Compiler: `CharacterDef::check`, `object::character` (`compiler/src/object.rs`). Engine: `e_draw_prefab_anim` (`src/e_engine.h`), `e_anim_pose` (`src/e_anim.c`), `r_parts` (`src/e_rendering.c`). Which animation plays: `g_characters_draw` and `G_CHAR_ANIM_*` (`g_character.h`) | regenerate; `test_limbs` (`E_TEST_PPM_DIR` shows the poses) |
| Give an object distant sprites, or change its levels of detail | `impostor` (`size`, `directions`, `mirror`, `frames`), `lod` and `far_mesh` in the object file (`docs/formats.md` §5.3). Compiler: `compiler/src/impostor.rs` (posing, software render, atlas) and `impostor` in `object.rs`. Engine: the choice in `r_cull_instance`, the quad in `r_sprite` (`src/e_rendering.c`), the direction and frame in `e_anim_sprite_cell` (`src/e_anim.c`) | regenerate; `test_limbs` (`limbs_impostors.ppm`) |
| Change the controls | `G_BTN_*` in `game.h`; input → intent in `g_intent_from_input` (`g_character.c`); the desktop keys in `main.c` (key table); NumWorks keys in `main_numworks.c`; the controls comment in `game.h` | rebuild |
| Edit the city layout (heights, grounds, walls, placed objects) | placed objects, spawns and terrain materials in `assets/scenes/city.scene.json`; the grids in `city.scene.ground.pgm`, `city.scene.heights.pgm`, `city.scene.flags.pgm` (format: `docs/formats.md` §4; the small test map is `test.scene.*`) | regenerate. Roads must stay straight, ≤ 8 cells wide, with rectangular junctions; `test_lamps_city` checks the street lamps' placement rules |
| Add a 3D model (object) | `assets/objects/<name>.object.json` (format: `docs/formats.md` §5); its materials go in `materials` of `assets/project.json`. For a thin model whose bounding box looks wrong from afar, give it an authored `far_mesh` | regenerate; use it in C as `DATA_PREFAB_<NAME>`. Indices follow the alphabetical order of the files: never hard-code them |
| Change the corpse, weapon, impact or lamp models | `corpse`, `pistol`, `rifle`, `impact`, `streetlamp` in `assets/objects/` (origin where the game places them, front towards −Z) | regenerate; C uses `DATA_PREFAB_CORPSE`/`PISTOL`/`RIFLE`/`IMPACT`/`STREETLAMP` |
| Make a material unlit or unfogged | `"unlit": true` / `"no_fog": true` on it in `assets/project.json` (`E_MAT_UNLIT`, `E_MAT_NO_FOG`) | regenerate |
| Add a ground type | a material in `assets/project.json`, then its name in `terrain.materials` of the scene | regenerate; the macro is `DATA_GROUND_<NAME>` |
| Change the RAM heap size | `E_HEAP_SIZE` in `src/e_config.h` | NumWorks has only ~149 KB in all: run `make -f Makefile.numworks size` |
| Make the NumWorks emulator's speed match the calculator | `nw_timing_defaults` in `platform/numworks/emu/timing.c`; try values first with the `NW_*` variables | `make -f Makefile.numworks sim-shots` (report) |
| Speed up or profile the rasterizer | the fills in `src/e_raster.c` (`r_fill_*`, `r_span_*`), the setup (`e_raster_prep*`), the setup cache and bin-time guard-band clipping in `src/e_rendering.c` (`r_draw`, `r_store_clipped`) | measure on the host with `tests/bench_city.c` (whole city frames, frame hash) and `tests/bench_raster.c` (ns/px); on the Casio with TinyBench (`platform/casio/README.md`); `test_raster_city` checks every raster path draws the same pixels |
| Change the per-frame buffer limits | `E_MAX_VERTS`, `E_MAX_TRIS`, `E_MAX_BIN_ENTRIES` in `src/e_config.h` (measured worst cases in the comments) | rerun `tests/bench_city.c` (prints the maxima) and `test_city` |
| Change the draw distance (26 m today) | every item of [Draw distance](#draw-distance) below | regenerate both data sets, rebuild, `ctest`, `cargo test` |

### Draw distance

To change only how far one sees through the haze, edit the scene's fog (row "Change the fog"):
geometry is still processed up to the draw distance.

To change the distance itself (`D`, in metres):

| Where | What |
|---|---|
| `E_DRAW_DISTANCE` in `src/e_config.h` | the far plane. `E_FOG_START` (12 m, same file) must stay below it |
| `DRAW_DISTANCE_M` in `compiler/src/ir.rs` | the same value (the PVS and the scene and object checks use it) |
| `assets/scenes/*.scene.json`, `assets/objects/*.object.json` | `environment.fog.end` and the third `lod` value of every object must be ≤ `D`, each `lod` list never decreasing; set them to `D` to avoid pop-out (the street lamp's second value too: `test_lamps_city` expects `D`) |
| `compiler/src/object.rs`, `compiler/src/scene.rs` | `default_lod` is `[16, 24, D]` (below 24 m, lower the first two for objects without `lod`); `default_fog_end` is `D` |
| `G_AI_SPAWN_MIN_DIST` in `g_ai.h` | 18 m; must stay below `G_AI_SPAWN_MAX_DIST` (`D` − 2 m), so lower it when `D` ≤ 20 |
| `g_wpn_defs` in `g_weapon.c` | the rifle range is a literal `E_FX(26)`, the pistol's `E_FX(20)`: keep both ≤ `D` so nothing is hit unseen |
| Tests that write 26 | `tests/test_weapon.c` (range check, test prefab LODs), `tests/test_rendering.c` (`fog_range_comes_from_the_game_data`), `compiler/tests/sample_assets.rs` (street lamp `lod_dist`) |

**Upper limit:** `D` ≤ 32 m × 9/11 ≈ **26.18 m** with the 3×3 chunk window (static assert at the
end of `src/e_config.h`). Going further is an engine change:
- `E_ACTIVE_CHUNKS_SIDE` 5 (`D` ≤ ~52 m) and `ACTIVE_CHUNKS_SIDE` in `compiler/src/ir.rs`;
- the PVS masks are 16 bits (`e_chunk.pvs`, `compiler/src/pvs.rs`) and 25 are needed: widen
  them and bump `E_ASSETS_VERSION`;
- measure again the frame buffers (`E_MAX_VERTS`, `E_MAX_TRIS`, `E_MAX_BIN_ENTRIES`), the
  NumWorks RAM and the Casio frame rate.

### New features

| I want to… | Edit | Then |
|---|---|---|
| Add a new game module | a new `g_<name>.c/.h` at the root; include its header from `game.h`; add the `.c` to `tests/game_unity.h`; prefix its file-local names `g_<abbr>_` | the builds glob `g_*.c` |
| Add a field to the data format | `src/e_assets.h` **and** `compiler/src/emit_c.rs` (the `CStruct` tables and the size test) **and** the IR (`compiler/src/ir.rs`), then bump `E_ASSETS_VERSION` in both | regenerate both data sets; update plan.md §3.6 |
| Add an engine feature | `src/e_<module>.c/.h` (globbed); expose it via `e_engine.h` only if the game needs it | add `tests/test_<module>.c` |

## 2. Engine (`src/`): who does what

| File | Role | Key entry points |
|---|---|---|
| `e_types.h` | fixed point `e_fx` 16.16, `e_angle`, `e_color`, compiler macros (`E_INLINE`, `E_ASSERT`, `E_STATIC_ASSERT`, `E_FAIL`) | `e_fxmul`, `e_fxdiv`, `E_FX`, `E_FX_FRAC`, `E_ANGLE_DEG` |
| `e_config.h` | **every limit and budget**: screen, bands, heap, world grid, draw distance, fog defaults, PVS, dynamic objects | — |
| `e_assets.h` | the data contract with the compiler (meshes, palettes and shade LUT, materials, prefabs, cells, chunks, road graph, `e_game_data` with fog) | `e_palette_row` |
| `e_math.h` | vectors, 3×3 matrices, sin/cos LUT, `e_atan2`, `e_recip`, `e_fxsqrt` | header only |
| `e_memory.*` | static heap: persistent arena, frame arena, pools | `e_mem_persistent`, `e_mem_frame`, `e_arena_alloc`, `E_ARENA_NEW` |
| `e_world.*` | cell grid, sloped cells, 3×3 active chunks, box collisions (steep cells block going up), floor queries, raycast | `e_world_cell_at(_pos)`, `e_world_slope_at`, `e_slope_eval`, `e_world_height_at`, `e_world_move_box` (`cell_top_over`, `scan_footprint`), `e_world_floor_under`, `e_world_raycast` |
| `e_roads.*` | road-graph queries for AI drivers | `e_road_nearest_lane`, `e_road_lane_point`, `e_road_lane_info_get`, `e_road_next_lane`, `e_road_turn` |
| `e_camera.*` | camera, view matrix, frustum tests | `e_camera_follow`, `e_view_setup`, `e_view_sphere_visible` |
| `e_raster.*` | band rasterizer: flat, textured and floor triangles, spans; prepared triangles (setup once, draw per band; any colour row stride) and the guard-band clipper | `e_raster_tri_flat`, `e_raster_tri_tex`, `e_raster_tri_floor`; `e_raster_prep`, `e_raster_prep_tex`, `e_raster_draw_flat`/`_tex`/`_floor`, `e_raster_clip_guard` |
| `e_rendering.*` | frame pipeline: culling, LOD, PVS, transform, clipping (near plane, and the guard band at bin time), fog levels, binning per band, the setup cache, band targets, `present` | `e_renderer_init` (fog levels are set here), `e_renderer_submit`, `e_renderer_frame`; `r_store_clipped`, `r_draw`; `e_renderer.raster_path` (tests) |
| `e_anim.*` | limbed characters and sprites: animation lookup, posing the parts, picking a sprite | `e_character_anim`, `e_anim_pose`, `e_anim_sprite_cell` |
| `e_cutscene.*` | the cutscene player: clock and waits, camera and actor tracks, events, subtitles | `e_cut_step`, `e_cut_camera_apply`, `e_cut_draw`; public API `e_cutscene_*` |
| `e_text.*` | the 2D layer: UTF-8, glyph lookup, the queue of lines and rectangles, drawn into each band | `e_overlay_text`, `e_overlay_rect`, `e_overlay_draw`; `e_text_width`, `e_text` |
| `e_engine.*` | public API, update/render loop, stats | `e_init`, `e_update`, `e_render`, `e_render_to` (band target, `e_target_fn`), `e_draw_prefab`(`_anim`, `_rot`), `e_draw_text`, `e_draw_rect`, `e_engine_world`, `e_engine_camera` |
| `e_hooks.c` | weak defaults for the platform hooks | `e_platform_time_us`, `e_assert_fail` |

## 3. Game (root `g_*`, `game.*`)

| File | Role | Key entry points |
|---|---|---|
| `game.h` | **frame order**, controls, the shared inline helpers, `g_state`, the button bindings | read its header comment first |
| `game.c` | `g_init`/`g_update`; steps characters (and `g_characters_tick`), then weapons, then cars; follow, driving, death (`G_CAM_DEAD_FOCUS`) and debug cameras; respawn of a dead player after `G_PLAYER_RESPAWN_TIME` | `g_step_characters`, `g_step_vehicles`, `g_camera_follow`, `g_camera_target`, `g_spawn`, `g_set_player` (refuses the dead) |
| `g_character.*` | the generic character (player, pedestrians, story); intents; pool; health and death | `g_character_spawn`, `g_character_step`, `g_set_player`, `g_intent_from_input`, `g_character_damage`, `g_character_kill`, `g_character_revive`, `g_characters_tick`, `g_characters_draw` (corpses with `DATA_PREFAB_CORPSE`) |
| `g_vehicle.*` | cars: physics, grid collisions (probe points), pushing or crushing characters, enter/exit/steal | `g_vehicle_spawn`, `g_vehicle_step`, `g_vehicle_try_enter` (refuses the dead), `g_vehicle_exit`, `g_vehicle_draw`; crushing in `g_veh_crush` / `g_veh_push_characters` |
| `g_ai.*` | pedestrian brain (sidewalks, flee), driver brain (lanes, junctions, U-turns), spawner, alerts | `g_ai_update`, `g_ai_think`, `g_ai_drive`, `g_ai_alert` (flee for `G_AI_ALERT_FLEE_TIME`), corpse removal in the spawner (`g_ai_owned_corpse`) |
| `g_cutscene.*` | the game around a cutscene: frozen world, reactions to events and to the end, the intro | `g_cutscene_play`, `g_cutscene_update`, `g_cut_on_event`, `g_cut_on_end`, `g_cutscene_set_intro` |
| `g_hud.*` | the on-screen information: health and weapon; frame rate and camera position in debug mode | `g_hud_update`, `g_hud_draw` |
| `g_weapon.*` | pistol and rifle: hitscan, auto-aim (cone test without division, ≤ 2 raycasts per shot), fire-rate tick accumulator, impact ring, weapon in hand | `g_weapon_update`, `g_weapon_fire`, `g_wpn_find_target`, `g_weapon_give`, `g_weapon_next`, `g_weapon_draw`, `g_weapon_hand_pos`, `g_weapon_impact` |

**How a frame flows** (details in `game.h`; a running cutscene replaces all of it,
`g_cutscene_update`):
1. input becomes the player's intent;
2. `g_ai_update` writes the AI intents;
3. the characters step;
4. the weapons fire;
5. the cars step with their driver's intent;
6. the camera moves;
7. `e_draw_prefab` or `e_draw_prefab_anim` is called for everything that moves, then the HUD
   (`g_hud_draw`).

## 4. Asset compiler (`compiler/src/`, Rust)

| File | Role |
|---|---|
| `main.rs` | CLI (`assets/ -o <dir> [--project x.project.json] [--report]`) |
| `project.rs` | `project.json` schema (`start`, `player`, `sun`, `materials`, `budget`, `font`, `texts`, `extends`) and the helpers of every reader: `read_json`, `check_header`, `check_name`, `scan` (alphabetical order), `degrees_to_angle` |
| `scene.rs` | `*.scene.json` and its PGM grids (`TerrainGrids`) → cells, chunks, instances, spawn; `environment` (sky, fog); the `flags` bits (`SCENE_FLAG_*`) |
| `pgm.rs` | binary PGM images (`P5`, max 255): read and write |
| `font.rs` | the glyph sheet (`fonts/*.png`) and the checks on the texts |
| `cutscene.rs` | `*.cutscene.json`: checks, terrain heights, subtitle wrapping, event names |
| `object.rs` | `*.object.json` → triangles (fan of each face, `double_sided`, UVs), `far_mesh`, project materials (`Materials`) |
| `compile.rs` | the pipeline: project → start scene → terrain materials → objects → map → roads → PVS → palette/LUT → `IrGame` |
| `ir.rs` | the intermediate representation and the shared constants (`DRAW_DISTANCE_M`, …) |
| `library.rs`, `mesh.rs`, `texture.rs` | texture and material registry, mesh quantization and lighting, generated box LOD, PNG textures |
| `roads.rs` | road graph from the `road` cells |
| `pvs.rs` | per-chunk potentially visible sets |
| `palette.rs`, `color.rs` | shared palette, light × fog shade LUT (blends to the fog colour) |
| `emit_c.rs` | writes `data.c`/`data.h`; `ASSETS_VERSION`; the C struct layouts (keep them in sync with `e_assets.h`) |
| `report.rs` | the `--report` budget table |
| `tests/sample_assets.rs` | integration tests on both scenes, and the error paths of the object and project files |

Regenerate after any asset or compiler change:
```bash
cargo run --manifest-path compiler/Cargo.toml -- assets/ -o . --report
cargo run --manifest-path compiler/Cargo.toml -- assets/ --project test.project.json -o tests/small
```

## 5. Platforms

| File | Role |
|---|---|
| `main.c` | desktop raylib: window ×3, the key table, `--frames N --screenshot out.png` |
| `main_numworks.c` + `Makefile.numworks` | NumWorks app; RAM limit `NW_RAM_*` |
| `platform/numworks/emu/` | N0120 emulator (`sim-run`): hardware numbers in `nw_timing_defaults` (`timing.c`), memory map in `nwemu.h` + `guest.ld` |
| `platform/numworks/sim/` | EADK on raylib: screen and keys of both emulators; host UBSan build (`host-run`) |
| `main_casio.c` + `platform/casio/` | Casio fxSDK/gint: bands drawn straight into the VRAM (`band_target`, `e_render_to`), overclock (`CASIO_OVERCLOCK`, `speed_enter`/`speed_leave`, `clock_resync`) and the TinyBench benchmark (`CASIO_BENCH`, `bench_main`, report in `TEBENCH.txt`); see `platform/casio/README.md` |
| `src/e_raster.h` `e_raster_profile` | fine raster timings, pixel counts, setups and guard-band clips, compiled in only with `E_PROFILE_RASTER` (TinyBench, `tests/bench_city.c`) |
| `tests/bench_city.c`, `tests/bench_raster.c` | host benchmarks, built by hand (commands in their header): whole city frames with the pipeline counters and a frame hash; raster ns/px |
| `docs/bench/` | saved TinyBench reports (Casio measurements) |
| `docs/devices.md` | device setup, the hardware checklist and the measured numbers |
| `docs/formats.md` | the source formats (project, scene, object, cutscene) and the order of work; its status line says which steps are implemented |

## 6. Tests (`tests/`)

| Test | Covers |
|---|---|
| `test_types`, `test_math`, `test_memory`, `test_raster`, `test_world`, `test_camera`, `test_roads` | the engine modules, one each |
| `test_rendering` | the pipeline, fog levels and RAM, on the small map; sloped cells without holes (`sloped_cells_have_no_holes`, frames `slopes_*.ppm`) |
| `test_scenes` | the scene table of the test project, `e_set_scene`, both doors between the map and the room (only the player's state goes along, the room's camera) |
| `test_cutscene` | the cutscene player (compiled and hand-written cutscenes, camera, waits, events, skip, subtitle pixels, actors) and the game's side |
| `test_text` | the 2D layer against a reference painted from the font (clipping, bands, UTF-8, limits, one-frame lifetime) and the HUD |
| `test_limbs` | limbed characters: animation lookup, parts drawn near and whole far, poses and loops (frames `limbs_*.ppm`) |
| `test_game`, `test_character` | player, camera, character pool, `g_set_player` |
| `test_vehicle` (+ `_city`) | car physics, collisions, enter/exit |
| `test_ai` | pedestrians, drivers, spawner (on the city) |
| `test_city`, `test_roads_city` | the big map: views, roof camera, lanes |
| `test_weapon` | weapons on the small map: give/next, fire rate, auto-aim, walls, impacts, hand position (`E_TEST_PPM_DIR` → `weapon_*.ppm`) |
| `test_raster_city` | T10: the cached, uncached and pre-T10 raster paths draw byte-identical city frames (3000 random views), a frame arena too small for the setup cache, band targets with a row stride |
| `test_lamps_city` | the M6 props and the city's street lamps (placement, unlit light, props frame) |
| `test_death` | deaths, corpses, crushing thresholds, alerts, respawn (small map) |
| `test_death_city` | 2 minutes in the city running pedestrians over, the crush cost, `death_*.ppm` frames |

Helpers:
- `E_TEST_PPM_DIR=<dir>` writes the frames as PPM;
- `tests/game_unity.h` builds the whole game into a test;
- `g_ai_set_enabled(0)` keeps the spawner out of tests that check pool indices;
- `small/data.c` is the small map and `../data.c` the city; one test executable cannot hold both.
