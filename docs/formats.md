# Source formats (projects, scenes, objects, cutscenes, logic)

The contract between the asset compiler (`workflow/compiler/`), the engine and the editor. The
types are in `workflow/formats/`, which also writes the files in one canonical layout. Every source file is version 1, except the scenes (version 4) and the project (version 2); the compiled data format is `src/engine/e_assets.h`,
version `E_ASSETS_VERSION` 16. Code comments cite the section numbers of this document: keep
them. Object attachments (§5.4) are not implemented, and the compiler rejects them. There is no
audio.

## 1. Decisions

- The content lives in the project's own **scene** and **object** files, written by hand today
  and by the editor later.
- The ground is a **height level** (terrain) used for the base collisions.
- **Objects** are placed on it and add their own collisions. A bridge is an object: its
  collisions take over from the ground. A tunnel is lowered ground under such an object.
- A grid streams the world, indexes the collisions and carries the visibility sets.
- Interiors are **other scenes**; the game switches from one to another.
- The engine plays **cutscenes** by name, with **subtitles**.
- The rules of a game stay in C. The files carry content, **entities** that send each other
  messages and **gamestates** ([logic.md](logic.md)).
- The compiler turns the sources into C arrays (`data.c`, `data.h`): C handles the pointers and
  the byte order of each target (big-endian Casio, little-endian NumWorks).
- The compiler does one thing: read these files and write those arrays. A tool that generates
  asset files is a separate program of `workflow/`, run by hand and never by the build
  ([test_assets_gen](../workflow/test_assets_gen/README.md)).

## 2. Layout

```
projects/<game>/                one game (see projects/README.md)
  project.json                  global settings and the start values
  scenes/<name>.scene.json      one world: terrain materials, environment, placed objects
  scenes/<name>.scene.ground.pgm   terrain: material of each cell (binary PGM image)
  scenes/<name>.scene.heights.pgm  terrain: four corner heights of each cell
  scenes/<name>.scene.flags.pgm    terrain: flags of each cell (optional)
  objects/<name>.object.json    one model: shapes, collisions, zones, levels of detail
  objects/maps/<scene>/<name>.object.json   a block drawn in a scene, compiled with it only
  scenes/<scene>.<name>.group.json  a loadgroup of a scene (§9.4)
  classes.json                  the game's entity classes (§9.3, optional)
  gamestates/<name>.gamestate.json  a state machine (§10)
  cutscenes/<name>.cutscene.json  camera, actors, events and subtitles over time
  materials/<name>.material.json  one surface: a colour or a texture (§3.1)
  ui/<name>.ui.json             a panel: a menu or an overlay (§11)
  ui/<name>.image.png           an image of the panels
  textures/<name>.png
  fonts/<name>.png              glyph sheet for the text
```

The folders are free: this is the layout of the demo. The suffix of a file says what it is, and
the compiler finds it in any folder. Fixed: `project.json` and `classes.json` at the top, the glyph
sheets in `fonts/` (every other PNG is a texture, but for `.image.png`), the blocks of the maps in `objects/maps/`, and
the grids, the traffic and the loadgroups of a scene next to it. A name is unique among the files
of its type, whatever their folders: references are names, so moving a file changes nothing else.

A folder may hold a `folder.json`, for the editor; the compiler does not read it. `id` is unique and
stays when the folder is renamed or moved, `color` is optional:

```json
{ "format": "quart16.folder", "version": 1, "id": "city_assets", "color": "#5b8c3a" }
```

The build compiles a project with `E_GAME_PROJECT` ([build.md](build.md#assets)).

Common rules:

- UTF-8 JSON. Each file starts with `"format"` and `"version"`. Unknown keys are errors.
  The terrain grids are the only non-JSON files: big arrays of bytes, kept out of the JSON so
  that it stays readable (§4.1).
- **Names, never indices.** A file name is the resource name (`[a-z0-9_]+`), like material,
  spawn, instance and text names. The compiler assigns indices in alphabetical order; C code
  only uses the generated `DATA_*` macros (an object is a prefab of the engine:
  `DATA_PREFAB_<NAME>`).
- Units: metres, Y up, X east, Z south. Angles in degrees, counter-clockwise seen from above,
  0 = north (−Z), like `e_angle`.
- Colours are `"#rrggbb"`.

### Generated names

| Macro or symbol | From |
|---|---|
| `g_game_data`, `g_scene_<name>`, `g_scenes`, `DATA_SCENE_<NAME>` | the scenes; `g_game_data` is the start scene |
| `DATA_PREFAB_<NAME>`, `DATA_PREFAB_COUNT`, `DATA_PLAYER_PREFAB` | objects; the project's `player` |
| `DATA_ANIM_<OBJECT>_<NAME>` | character animations |
| `DATA_GROUND_<NAME>` | terrain materials: the values of `e_cell.ground` |
| `DATA_ROAD_NODE_COUNT`, `DATA_ROAD_LANE_COUNT` | the road graph of the start scene |
| `DATA_MAP_CELLS_W`, `_H` | the size of the start scene in cells |
| `DATA_SPAWN_<SCENE>_<NAME>`, `DATA_INSTANCE_<SCENE>_<ID>`, `DATA_INSTANCE_COUNT` | spawns and instances |
| `DATA_TAG_<TAG>`, `DATA_PROP_<KEY>` | zone tags (from 1) and instance prop keys |
| `DATA_TEXT_<NAME>`, `DATA_CUTSCENE_<NAME>`, `DATA_EVENT_<NAME>`, with their `_COUNT` | texts, cutscenes, cutscene events |
| `DATA_CLASS_*`, `DATA_IN_*`, `DATA_OUT_*`, `DATA_KEY_<CLASS>_<KEY>`, `DATA_<ENUM>_*`, `DATA_STATE_*` | `classes.json` |
| `DATA_ENT_<SCENE>_<ID>`, `DATA_GROUP_<SCENE>_<NAME>` | entities with a state, loadgroups |
| `DATA_GAMESTATE_*`, `DATA_GS_STATE_<G>_<STATE>`, `DATA_VAR_<G>_*`, `DATA_FLAG_*`, `DATA_RESULT_<G>_*` | gamestates |
| `DATA_OBJECT_<ROLE>` | the prefab of each role of `classes.json` that takes one object, `E_NO_PREFAB` without |
| `DATA_POOL_<ROLE>(X)`, `_PICKS(X)`, `_COUNT` | the pools: `X(OBJECT, prefab, PROFILE)` per object, `X(index)` as many times as it weighs, the number of objects |
| `DATA_VEHICLE_PROFILE_<NAME>_<FIELD>`, `DATA_ACTOR_PROFILE_<NAME>_<FIELD>`, `DATA_WEAPON_PROFILE_<NAME>_<FIELD>` | the profiles (§3.2) |
| `DATA_UI_PANEL_<NAME>`, `DATA_UI_VALUE_<NAME>` | the panels (§11), the values of `classes.json` |
| `DATA_ENT_UI_<PANEL>`, `DATA_ENT_UI_<PANEL>_<BUTTON>` | their entities |

## 3. Project file

```json
{
  "format": "quart16.project", "version": 4,
  "name": "TinyCity",
  "start": "city",
  "scenes": ["city"],
  "gamestates": [],
  "objects": {
    "player": "player",
    "car": [
      { "object": "car", "profile": "sedan", "weight": 2 },
      { "object": "car_red", "profile": "sport" }
    ]
  },
  "budget": { "flash_kb": 512, "max_tris_per_object": 256, "max_verts_per_object": 512 },
  "font":  { "image": "default", "glyph": [6, 9], "chars": " !?ABC…abc…éèàç…" },
  "texts": { "hud_health": "Vie", "weapon_pistol": "Pistolet" }
}
```

- `name` (optional, default `quart16`): the game's name, 1 to 16 letters, digits, `_` or `-`. The
  build names every program after it (`build/desktop/<name>`, `<name>.nwa`, `<name>.g3a`), and it is
  the app's name on the calculators.
- `start`: the scene the game starts in. Where in it, its gamestates and its light belong to the scene
  (§4).
- `objects`: what each **role** of `classes.json` (§9.3) is given: the name of one object, or for a
  role that is a **pool** a list (at most 32, 8 for weapons, possibly empty) of objects the game
  draws from or, for weapons, offers.
  `player` is always required. Of each object of a pool:
  - `object`: its name, once in the pool;
  - `profile`: how it behaves (§3.2), by name;
  - `weight` (1 to 16, default 1; at most 255 in all): how often it is drawn. A type that is already
    in the world is drawn again, once, so the rare ones come a little more often than they weigh.
- `gamestates` (optional): the **global** gamestates, started with the game whatever its start
  scene, side by side (§10). With those of the start scene (§4), at most 4.
- `scenes`: the list of scenes to compile (default: every file of `scenes/`); the start scene
  must be one of them. Objects are found by scanning their folder.
- `budget` (all optional): `flash_kb` (default 512; the demo allows 5 120),
  `max_tris_per_object` (256), `max_verts_per_object` (512). Exceeding one is an error.
- `font` and `texts`: see §7. `texts` maps a name to a string; the game reads it as
  `DATA_TEXT_<NAME>`. Texts need a font.
- A game has one project file. `--start` and `--scenes` ([build](build.md#assets)) compile another
  start or other scenes without changing it: the tests and the editor's runs use them.

The compiler warns about unused textures and materials, dropped degenerate triangles, objects
larger than 16 m, and objects that disappear before the start scene's fog is full.

### 3.1 Material file

`<name>.material.json`, in any folder:

```json
{ "format": "quart16.material", "version": 1, "texture": "road" }
```

```json
{ "format": "quart16.material", "version": 1, "color": "#fff0c0", "unlit": true }
```

- Exactly one of `color` (`#rrggbb`) or `texture` (the name of a PNG); `unlit` and `no_fog` are
  optional (`E_MAT_UNLIT`, `E_MAT_NO_FOG`). At most 256 materials; the name `none` is reserved.
- Textures: PNG, power-of-two sides from 8 to 128; alpha below 128 is transparent. All textures
  and materials share one palette of 256 colours.
- The names of materials have no meaning: where cars and pedestrians go is in files of the scene
  (§4.1, §4.3).

### 3.2 Profile files

`<name>.vehicle.json`, `<name>.actor.json` and `<name>.weapon.json`, in any folder (`profiles/` by
default): how the objects of a pool behave. Every field is required; the table of fields is in `workflow/formats/src/profile.rs`,
and their meaning in `e_vehicle.h` and `e_actor.h` (metres, m/s, m/s²).

- Vehicle (`"format": "quart16.vehicle"`): `half_w`, `half_l`, `height`, `probe_half`,
  `max_speed`, `max_reverse`, `accel`, `brake`, `rev_accel`, `roll`, `drag`, `steer_rate`, `turn_radius`
  (metres), `yaw_rate_max` (degrees/s), `bounce`, `crush_speed`, `crush_kill_speed`, `crush_damage`.
  The limits are those of `e_vehicles_init`: `half_w` ≤ `half_l` ≤ 5 × `probe_half`, `probe_half` in
  1/16 m to `half_w`, at most 40 m/s.
- Actor (`"quart16.actor"`): `half_w`, `height`, `head`, `corpse_length`, `walk_speed`,
  `run_factor`, `accel`, `jump_speed`, `turn_rate` (degrees/s), `max_health` (1 to 255), and an
  optional `corpse`, an object instead of the game's.
- Weapon (`"quart16.weapon"`), its object being drawn in hand: `damage` (health per hit, 0 to 255),
  `period` (seconds between two shots, compiled to 1/64 s, at most 127/64), `max_ammo` (1 to 65 535),
  `range` (metres, at most 32), `aim_cone` (degrees each side of the heading for the auto-aim, below
  90), and the optional `text` (a text of the project that names it: the menu, the HUD) and
  `impact` (the object left where a shot hits, instead of the game's). Their meaning is in
  `src/game/g_weapon.h`.

Every profile compiles to `DATA_*_PROFILE_*` constants, whether a pool uses it or not: they cost no
flash until the game uses them. `CORPSE` and `IMPACT` are prefabs (`E_NO_PREFAB`: none), `TEXT` a
`DATA_TEXT_*` (-1: none), `PERIOD` 1/64 s.

## 4. Scene file

```json
{
  "format": "quart16.scene", "version": 5,
  "size": [128, 128],
  "pvs": true,
  "environment": {
    "sky": "#8cb8e0",
    "fog": { "enabled": true, "start": 12, "end": 26, "color": "#8cb8e0" },
    "sun": { "direction": [-0.4, -1.0, -0.3], "ambient": 0.35 }
  },
  "start": { "spawn": "start", "gamestates": ["story"] },
  "terrain": { "materials": ["road", "sidewalk", "grass"] },
  "spawns": { "start": { "pos": [131.0, 108.0], "yaw": 270 } },
  "entities": [
    { "id": "shop_01", "object": "shop", "pos": [120.0, 2.0, 96.0], "yaw": 90,
      "props": { "price_level": 2 } }
  ]
}
```

The grids of the terrain are in the files `city.scene.ground.pgm`, `city.scene.heights.pgm`
and `city.scene.flags.pgm` next to the scene file (§4.1).

- `size`: `[width, depth]` in cells.
- `origin` (optional): `"corner"` (default) or `"center"`, where the positions written in the
  scene's files are measured from: its spawns and entities, its loadgroups, its cutscenes, and
  the place a run starts at. With `"center"` they go from minus half the map to plus half: the
  compiler adds `size` metres (half the map's `2 * size`) to x and z, and from then on the engine
  measures from the north-west corner as always. The grids and the traffic file
  (`.traffic.bin`) are measured from the corner either way.
- `pvs` (default true): compute the potentially visible sets of the chunks.
- `environment`: `sky` (default `#8cb8e0`) and `fog`: `enabled` (true), `start` (12), `end`
  (26, at most 26), `color` (the sky). `0 ≤ start < end`.
- `spawns` (at least one): `pos` is `[x, z]` (standing on the terrain) or `[x, y, z]`; `yaw` in
  degrees. Sorted by name they are `e_game_data.spawns` (`DATA_SPAWN_<SCENE>_<NAME>`); the
  default one (`spawn_pos`) is `start.spawn`, else `start`, else the first.
- `start` (optional), what happens when the game starts in this scene: `spawn`;
  `gamestates`, started once at that moment, with the global ones. Going through a door starts and ends none.
- `environment.sun`: `direction` is the way the light travels (default `[-0.4, -1, -0.3]`),
  `ambient` the light of faces turned away, 0 to 1 (default 0.35). The light of the meshes and of
  the sprites is the start scene's: in a scene with another sun the engine computes the one of the
  meshes (`e_game_data.relight`), and the sprites keep it.
- `camera` (optional): `{ "distance": 3 }`, the follow camera's distance in metres in this
  scene (0.5 to 20), for small interiors.

### 4.1 Terrain

- Cells are 2 m. `size` sides are multiples of 16 (one chunk); at most 1 023 chunks.
- `terrain.materials` lists 1 to 256 materials; the ground grid indexes this list.
- The grids are **binary PGM images** (Netpbm `P5`, maximum value 255, one byte per pixel),
  so that any image tool can show them and the future editor writes them with a few lines.
  Rows go west to east, from the north row to the south row. The header may hold `#`
  comments.
  - `<name>.scene.ground.pgm`, `size[0]` × `size[1]` pixels: the cell's index into
    `terrain.materials`.
  - `<name>.scene.heights.pgm`, **twice** as wide and twice as high: each cell is a 2 × 2
    block of pixels holding its corners, `nw ne` on the first row and `sw se` on the second,
    in 0.25 m steps (0–255). A flat cell has four equal pixels; seen as an image, the file is
    the height map.
  - `<name>.scene.flags.pgm`, `size[0]` × `size[1]`: the flags below. Optional: without the
    file every flag is 0.
  - `<name>.scene.walk.pgm`, `size[0]` × `size[1]`: where pedestrians may go. 0: nowhere; 1:
    pavement; 2: a crossing, where they look before they step. Optional: without the file there
    is no pavement. The compiler drops the cells that are steep or whose centre is inside a
    blocking volume of the scenery. One level per cell: a bridge and what is under it share it.
  - Another size, a missing ground or heights file, or a value out of range is an error.
- Heights: **four corner heights per cell**.
  - Corners of neighbouring cells may be equal (smooth slopes) or differ (kerb, cliff).
  - A cell is two triangles split along the NW–SE diagonal. With `u` east and `v` south in
    `[0, 1]`:
    - `u >= v`: `h = nw + (ne - nw) u + (se - ne) v`;
    - otherwise: `h = nw + (se - sw) u + (sw - nw) v`.
  - Where two neighbours' shared edges differ, the engine draws the vertical face between
    them (two triangles when the edges cross).
  - A sloped top is drawn as two perspective-correct textured triangles (one texture repeat
    per cell, like the flat tops), each with its own light and fog level. Flat cells keep
    the faster horizontal path.
  - A triangle rising more than 45° makes the cell steep: a wall going up, walkable going
    down or across. The camera ray sees a sloped cell as a column of its highest corner.
  - At most 256 sloped cells per chunk.
- Flags, bits that add up: `1`, do not draw the cell (an object covers it); `8`, water: whoever
  stands on the cell top drowns and a vehicle sinks (its material is what is drawn: a blue one).
  Walls come from object volumes, stairs and ramps from corner heights; the values 2 and 4 are
  rejected with that advice.
- The map border is a wall.
- A new terrain should leave room for digging: start it at a height such as 16 (4 m) when a
  scene needs tunnels.

### 4.2 Entities

The entities with an object are the engine's instances. The keys below are for every one; `class`,
`name`, `keys`, `outputs`, `disabled`, `reset` and `zone` are in §9. Without `class` an entity is
scenery (`prop_static`): it has no state and costs no RAM.

- `id`: unique in the scene and **stable** (an editor must never renumber). C code reaches a
  named instance through `DATA_INSTANCE_<SCENE>_<ID>`: its index in
  `e_game_data.instances`, numbered chunk after chunk (`e_world_instance` gives its
  position).
- `object`: an object name. `pos`: the object's origin, absolute metres.
- `yaw` (degrees, default 0); `pitch` and `roll` (optional) tilt it: R = Ry(yaw) Rx(pitch)
  Rz(roll), each right-handed (pitch > 0 raises the −Z front, roll > 0 the +X side). An object
  with blocking volumes or zones cannot be tilted (they are upright prisms). No scale.
- `props`: integer values, or references `"scene:<name>"`, `"spawn:<name>"` and
  `"text:<name>"` (a text of the project file, §7), which the compiler turns into indices (a
  spawn is looked up in the scene given by the same props, else in its own scene). Keys become
  `DATA_PROP_<KEY>` (alphabetical, at most 256), read with `e_world_prop`. Values are 32-bit
  integers. Free strings are not prop values: put them in `texts`.

### 4.3 Traffic

`<name>.scene.traffic.bin`, optional, says where cars drive: **nodes** placed anywhere, joined by
**roads**. The editor's Traffic tool writes it (`workflow/formats/src/traffic.rs` reads and writes
it). Little-endian, positions and sizes in 1/16 m:

| Part | Fields |
|---|---|
| header, 12 B | `"TETR"`, u16 version (1), u16 number of nodes, u16 number of roads, u16 0 |
| node, 12 B | u16 id (unique, not 0, stable), u16 flags (1: the drivers do not take turns), u16 x, u16 y, u16 z, u16 radius (0: computed) |
| road, 8 B | u16 node a, u16 node b, u8 lanes a to b, u8 lanes b to a (0 to 2, not both 0), u8 lane width (1 to 8 m), u8 speed limit (m/s, 0: none) |

- At most 1 024 nodes and 2 048 roads, one road between two nodes. The route table takes one
  byte per lane and node and must stay under 2 MiB (`MAX_ROUTE_BYTES`, `compiler/roads.rs`): a
  grid of two-way streets reaches it between 27 × 27 and 28 × 28 junctions (729 pass, 784 do
  not), so leave out the nodes a straight road does not need. Any angle; a bend is a chain of
  nodes with two roads each. Cars keep right; the line between the nodes is the middle of a two-way
  road, and one-way roads are centred on it.
- The lanes stop at the **radius** of a node. Computed, it is `w / tan(t / 2)` for two neighbouring
  roads of half width w at the angle t (w at a right angle, 0 in a straight line), at most 3 w.
- Cars turn round where a single road ends: it must have a lane back.
- A turn over 110° is not taken where there is another exit: a car would cut the corner.
- `y` tells a bridge from the road under it: a car follows a lane within 3 m of its height. Over
  hills, add nodes so that the straight line between two of them stays within that.
- Errors, with the nodes: a road too short for its junctions, over 1 024 m or out of the map, and a
  node that cars can reach but not leave.

## 5. Object file

```json
{
  "format": "quart16.object", "version": 1,
  "lod": [14, 20, 26],
  "volumes": [
    { "role": "solid", "base": [[0, 0], [6, 0], [6, 0.3], [0, 0.3]],
      "bottom": 0, "top": 3, "material": "brick" },
    { "role": "zone", "tag": "shop", "base": [[1, 1], [5, 1], [5, 3], [1, 3]],
      "bottom": 0, "top": 2 }
  ],
  "meshes": [],
  "attachments": []
}
```

The origin and the −Z front are whatever the author puts there (no automatic pivot). An object
needs something drawn: a mesh, or a `solid` or `detail` volume.

### 5.1 Volumes

A volume is a prism with a **convex base** seen from above.

- `base`: 3 to 8 points `[x, z]` of a convex polygon, in either direction (the compiler
  stores them counter-clockwise seen from above).
- `bottom`, `top`: a height, or one height per base point (the points of a cap must be
  coplanar). `top >= bottom` everywhere, so a wedge (ramp) is allowed.
- `material` (drawn roles only, required): one name, or `{ "top": …, "sides": …,
  "bottom": … }`, a missing face or `"none"` not being drawn.
- `uv_scale`: metres per texture repeat, default 2 (one repeat per cell, like the terrain).
  Caps are mapped from X/Z, sides along the edge and the height.
- The faces of the drawn volumes join the object's mesh, after its `meshes`.
- The `solid` and `collision` volumes also hide what is behind them for the visibility sets
  where they stand on the terrain, like the `occluder` ones.
- A building drawn by a free mesh needs a `collision` volume of its footprint.

| Role | Drawn | Blocks | Other |
|---|---|---|---|
| `solid` | yes | yes | walls, floors, ramps, bridge decks |
| `detail` | yes | no | decoration |
| `collision` | no | yes | simple shape around a free mesh |
| `zone` | no | no | has a `tag` (`DATA_TAG_<TAG>`, numbered from 1 in alphabetical order) |
| `occluder` | no | no | hides what is behind it, for the visibility sets |

### 5.2 Free meshes

For shapes that volumes cannot describe (cars, props). Drawn, never blocking.

An object's `meshes` is a list. Each mesh has a `name` (unique in the object), points, and
faces that join them. Here, the front of a torso:

```json
{
  "name": "torso",
  "vertices": [[-0.25, 0.9, -0.15], [0.25, 0.9, -0.15],
               [0.25, 1.5, -0.15], [-0.25, 1.5, -0.15]],
  "faces": [
    { "v": [3, 2, 1, 0], "material": "shirt", "double_sided": false }
  ]
}
```

- Coordinates are metres **from the object's origin**, within ±128 m (stored in 8.8 fixed
  point, 1/256 m).
- `v` lists vertex numbers of a **convex** polygon, **counter-clockwise seen from outside**.
- `material`: the name of a material (§3.1). A textured face adds `uv`, one `[u, v]` per vertex,
  in **texture repeats**: `[0, 0]` is the top left corner of the image, `[1, 1]` its bottom
  right corner, `v` grows downward, and `[4, 1]` repeats the image 4 times across.
  An untextured face ignores `uv`.
- `double_sided` is optional, false by default.
- The compiler triangulates each face as a fan around its first vertex, and computes the
  normals and the lighting. All the meshes of an object are merged into its full mesh.
- Engine limits: 1 024 vertices and faces per mesh, and the project's per-object budget. A
  character should use a few dozen.

### 5.3 LOD

- `lod`: `[full, far, impostor]` maximum depths in metres, never decreasing, the first above 0,
  the last at most 26 (default `[16, 24, 26]`). The engine uses the same rule for placed
  instances and for the objects the code draws (`e_draw_prefab`):

  | Depth | Drawn |
  |---|---|
  | below `full` | the full mesh (an animated character: its posed parts) |
  | below `far` | the far mesh, if there is one |
  | below `impostor` | the sprite (`impostor`, upright objects only), else a box |
  | beyond | nothing |

  Without a far mesh the impostor level starts at `full`.
- `far_mesh` (optional): an authored far version, with the shape of one entry of `meshes`,
  inside the full bounds. Without it the compiler generates a box in the object's mean colour
  when the full mesh has more than 12 triangles and `far > full`. `"far_mesh": "none"` asks for
  no far mesh at all.
- `impostor` (optional, any object): sprites for the impostor level, instead of the box.
  `size` (sprite texels, powers of two, 8–64 × 8–128, default 16 × 32), `directions` (4, 8
  or 16, default 8), `mirror` (store `directions / 2 + 1` and mirror the others: for a
  left/right symmetric object), `frames` (`{ "animation", "t" }`, for a character; default
  the rest pose only). The compiler renders the object (a character posed for each frame,
  else its full mesh) from each direction (orthographic, 4 × 4 samples per texel, the sun's
  light rounded to the engine's 8 levels, the most frequent colour per texel) into one atlas
  of at most 128 × 128 texels (an error says when it does not fit), with an unlit material.

  ```json
  "impostor": { "size": [16, 32], "directions": 8, "mirror": true,
                "frames": [ { "animation": "walk", "t": 0.0 } ] }
  ```

  The engine draws the sprite as one upright quad facing the camera (2 textured triangles,
  colour key), with the direction it is seen from and the last frame of its current
  animation at or before its time. The sprites are rendered from the horizontal: a low,
  wide object seen from above looks flat. A tilted object has no sprite (a box).
- An object should be at most 16 m across; the compiler warns above that. A long bridge is
  several instances (culling and fog work per chunk).

### 5.4 Attachments

Not implemented: `attachments` must be empty or absent. The intended shape is a list of named
points used by the code, `{ "name": "hand_r", "part": "arm_r", "pos": [x, y, z], "yaw": 0 }`
(`part` only for characters), for a weapon in hand, a driver's seat or a car door
([roadmap](../roadmap.md#features)).

### 5.5 Characters

A character is an object with a `character` section; its meshes are grouped in rigid parts.

```json
"character": {
  "parts": [
    { "name": "torso", "parent": null,    "joint": [0, 0.9, 0],    "mesh": "torso" },
    { "name": "head",  "parent": "torso", "joint": [0, 1.5, 0],    "mesh": "head" },
    { "name": "arm_r", "parent": "torso", "joint": [0.3, 1.45, 0], "mesh": "arm_r" }
  ],
  "animations": [
    { "name": "walk", "duration": 0.8, "loop": true,
      "keys": [ { "t": 0.0, "angles": { "arm_r": [30, 0, 0] } },
                { "t": 0.4, "angles": { "arm_r": [-30, 0, 0] } } ] }
  ]
}
```

- `mesh` is the name of one of the object's meshes; every mesh belongs to exactly one part.
  Meshes and joints are both measured from the character's origin (between its feet); the
  compiler makes each mesh relative to its joint.
- `joint` is the point the part turns around; `parent` is the part it follows and must be
  listed before it (none: a root, hanging from the origin). 1 to 16 parts.
- Angles are `[pitch, yaw, roll]` in degrees around the joint (R = Ry(yaw) Rx(pitch) Rz(roll),
  as for a tilted instance: pitch > 0 swings a hanging leg forward); a part left out of a key
  is at rest. The engine interpolates them between two keys, the short way round; a looping
  animation goes from its last key back to its first at `duration` (at most 65 s). Key times
  increase from 0 up to `duration`.
- All the parts at rest are also the object's full mesh, with its far mesh and box: the
  engine poses the parts only for an object drawn with an animation at the full level
  (`e_draw_prefab_anim`); placed instances stand in the rest pose.
- C: `e_draw_prefab_anim(e, prefab, pos, yaw, anim, time)`, `e_character_anim(d, prefab,
  "walk")`, `DATA_ANIM_<OBJECT>_<NAME>`. An actor type names its idle, walk and run
  animations ([gameplay.md](gameplay.md#actors)). The demo's player, pedestrians and officers
  (`projects/TinyCity/objects/`) are 10-part characters: torso, head, and each arm and leg in two
  parts (`arm_*` and `forearm_*` at the elbow, 1.15 m; `leg_*` and `shin_*` at the knee,
  0.42 m), the lower part a child of the upper one, so that the elbows (pitch > 0) and the knees
  (pitch < 0) bend; with `idle`, `walk` and `run` (4 keys each for walking and running). The
  frozen copy in `tests/assets/` keeps the 6-part ones (torso, head, arms, legs). All of them go from the parts
  straight to their sprites (`lod` `[12, 12, 26]`): 8 directions (5 stored), an idle frame,
  3 walk and 2 run frames.

## 6. Cutscene file

`e_cutscene_play(e, DATA_CUTSCENE_INTRO)` starts `cutscenes/intro.cutscene.json` (the demo
game calls `g_cutscene_play`, §8.4). No file is read while the game runs: the compiler turns
each cutscene into constant C arrays (`e_cutscene`), and its name into a constant. The same
structs can be written by hand in C and played with `e_cutscene_play_data`.

```json
{
  "format": "quart16.cutscene", "version": 1,
  "scene": "city",
  "duration": 6.0,
  "camera": [
    { "t": 0.0, "pos": [120, 4, 100], "target": [128, 1.5, 108] },
    { "t": 4.0, "pos": [126, 2, 104], "target": [131, 1.5, 108], "ease": "smooth" }
  ],
  "actors": {
    "vendor": {
      "object": "pedestrian",
      "keys": [
        { "t": 0.0, "pos": [134, 0, 108], "yaw": 90, "animation": "walk" },
        { "t": 3.0, "pos": [132, 0, 108], "yaw": 90, "animation": "idle" }
      ]
    }
  },
  "events": [ { "t": 4.5, "name": "give_pistol" } ],
  "subtitles": [
    { "t": 1.0, "duration": 2.5, "speaker": "Vendeur", "text": "Salut." },
    { "t": 4.0, "wait": true, "speaker": "Vendeur", "text": "Tu cherches quelque chose ?" }
  ]
}
```

- A cutscene is compiled when its `scene` is one of the compiled scenes (a scene that does
  not exist is an error). Its index is `DATA_CUTSCENE_<NAME>`.
- Times are seconds from the start, from 0 to `duration` (at most 3 600); each list is sorted
  by `t`. Positions are metres, at most 16 km from the origin.
- `camera` (optional: without it the camera stays where the game left it): position and point
  looked at, strictly increasing `t`. `ease` says how to reach this key from the previous
  one: `"linear"` (default), `"smooth"`, or `"cut"` (jump at `t`). Between two keys the
  position and the target move in straight lines. The compiler refuses a pitch beyond ±80°.
- `actors` (at most 12): objects drawn along their keys, without physics or collisions, only
  while the cutscene runs.
  - `object` names any object; a character one may take an `animation` per key.
  - A key without `animation` keeps the one before (the first: the rest pose). The
    animation clock restarts when the animation changes.
  - `pos` is `[x, y, z]`, or `[x, z]` to stand on the terrain. Between two keys the actor
    moves in a straight line and turns the shortest way; before the first key and after the
    last it holds it.
  - The reserved name `player` stands for the player's character and takes no `object`: it
    is drawn with the project's `player` object, the engine hides the player actor, and the
    pose it ends with is where the game puts the player afterwards.
- `events`: names the game reacts to in C (`DATA_EVENT_<NAME>`, alphabetical over the
  compiled cutscenes), like zone tags. Several may share a `t`.
- `subtitles`: see §7. `speaker` is optional. Each one has **exactly one** of `duration` (it
  must end by the cutscene's `duration`) or `"wait": true`. Two subtitles may not overlap,
  nor share a `t`.
- The top-level `duration` does not count the time spent waiting for the player.

## 7. Text and subtitles

There is no audio, so subtitles carry all the dialogue. Each one sets its own pace:

- `duration`: it disappears by itself and the cutscene goes on.
- `wait`: at `t` the cutscene time stops until the player presses the advance button. The
  camera and the actors stay where they are; looping animations go on. A small mark on screen
  shows that the game is waiting. Only a **new press** counts, so a held button does not run
  through several lines.

**Font.** Sources are UTF-8. The project file names the font:
`"font": { "image": "default", "glyph": [6, 9], "chars": " !?ABC…abc…éèàç…" }`.

- `fonts/<image>.png` is a sheet of `glyph`-sized cells read left to right, top to bottom
  (any number of columns). A pixel is set when it is opaque and bright (white on black).
- `chars` gives the character of each cell: at most 256, each once, with the space and `?`
  (shown for a missing character). A cell is at most 8 × 16 pixels; its width is the
  advance between characters.
- The compiler stores the glyphs sorted by code point, 1 bit per pixel (one byte per row).
  With the game's texts, the demo's 145 glyphs take 1.6 KiB of flash.
- `fonts/default.png` is the 6×9 font of X.Org `misc-fixed` (public domain, converted from
  `6x9.bdf`): ASCII, the French letters and a few punctuation marks.

**Texts.** `"texts": { "<name>": "<string>" }` in the project file.

- The compiler **fails on a character the font lacks**, on a line wider than the 320-pixel
  screen and above 128 characters. `\n` breaks a line.
- C reads one with `e_text(data, DATA_TEXT_<NAME>)`; an instance can carry one as the prop
  `"text:<name>"` (§4.2), for a shop name or a sign.
- Strings built or written in C work too (numbers, for instance); a character without a
  glyph then shows as `?`.

**2D layer.** `e_draw_text` and `e_draw_rect` queue text and plain rectangles for the next
frame, like `e_draw_prefab`. They are drawn in call order into each band after the 3D (and
after the sky fill), before `present`: at most 64 lines, rectangles or images and 512 characters per
frame. `e_text_width` measures a string.

**Subtitles** sit at the bottom, on a plain black box so that they stay readable: the
speaker on its own line in yellow, then the text. The compiler wraps each text at its spaces
in at most two lines (49 characters of the 6 px font; a no-break space holds words together,
`\n` forces a break) and **fails when it does not fit**.

## 8. Runtime behaviour

### 8.1 Collisions

The full rules are in [world.md](world.md#movement).

- A character collides as a **square box**: a footprint of side `2 * half_w` aligned with the
  world axes, whatever its yaw, and a height (`e_body`). It does not turn with the character,
  so turning never pushes it into a wall. The step limit is 0.5 m.
- A blocking volume is measured over the part of its base the footprint covers (lowest
  bottom, highest top there):
  - **overhead** when its bottom is at or above the head (`feet + height`): one walks under
    it;
  - **wall** when its top is above `feet + step`: the box stops flush against the base's
    extent in its band, and slides;
  - otherwise a **floor** one steps onto.
- **Falling** lands on the highest floor up to `feet + step` (`e_world_floor_at`), so one
  walks on a bridge deck, or on the ground below it.
- **Ceiling:** the bottom of a volume over the head stops an upward move.
- `e_world_height_at` is the highest surface at a point (terrain or a blocking volume's top,
  at any height).
- A terrain triangle steeper than 45° counts as a wall.
- The ends of a bridge must meet the ground within the step limit.
- The camera and the demo's weapons raycast against the terrain and the blocking volumes.
- The compiler lists, for every chunk, the volumes over its cells. The list stays in flash,
  and collisions use it whatever the visibility sets say: hidden objects still block.

### 8.2 Zones

The engine answers "which zones contain this point?" (`e_world_zones_at`: inside the base,
between the bottom and the top), each result giving the tag and the instance, hence its
`props` (`e_world_prop`) and its position (`e_world_instance`). The zones of an entity with a class
also drive it (`e_volume.entity`, §9).

### 8.3 Scenes

- All scenes are in flash. Each is an `e_game_data` sharing the textures, materials, meshes
  and prefabs; `scenes` lists them all (`g_scenes`, `DATA_SCENE_*`), the start scene being
  `g_game_data` and the others `g_scene_<name>`. `e_set_scene` repoints the world and the
  renderer (fog and light constants, active chunks, no pending dynamic object): no loading
  time, no extra RAM.
- The engine only changes the world; the game decides what follows. The demo's
  `g_scene_switch` (`game.c`) keeps **only the player's state** (health, weapons and
  ammunition; out of its car first), empties every pool (`e_play_reset`) and the impact
  markers, spawns the player at the target spawn and cuts the camera, at the scene's distance.
- **Doors** are entities of the demo's class `trigger_changescene` (keys `scene`, `spawn`, `use`) on an
  object with a zone: USE inside it goes there at the end of the frame (a door wins over a car).
  The test project has one each way between `test` and `test_room`; the city has none.
- Sun and ambient light are global (face light is precomputed by the compiler).
- Fog and sky are per scene. The shade table includes the fog colour, so **each different fog
  colour costs one more table**, up to 64 KB of flash (about 17 KB with the demo city's 69
  colours). A scene without fog adds none: it shares the start scene's table.
- Each scene has its own traffic and walk files (§4.1, §4.3).

### 8.4 Cutscenes

The **engine** plays them (`src/engine/play/e_cutscene.*`, API in `e_engine.h`), so that every
game gets them:

- `e_cutscene_play(e, id)` (or `_play_data`) refuses an invalid id, another scene's cutscene,
  a second one while one runs, or while events are left to take.
- `e_cutscene_step(e, in, dt)`, once per frame, reads the two buttons
  (`E_CUTSCENE_BTN_NEXT` = A, `E_CUTSCENE_BTN_SKIP` = SELECT, new presses only), moves the
  clock, places the camera and queues the actors and the subtitle.
- `e_cutscene_event(e)` gives the events one by one. At the end, or when skipped, **every
  remaining event fires, in order**.
- `e_cutscene_player(e, &pos, &yaw)` gives the pose of the `player` actor, at the end too.
  `e_cutscene_advance`, `_skip`, `_running`, `_waiting` complete the API.
- A scene change ends the cutscene and forgets its events.
- Actors are dynamic objects of the frame (`E_MAX_DYNAMIC`, shared with what the game draws).
  They take no slot of the actor pool.

The **game** decides the rest. In the demo (`g_cutscene.c`), the world stands still (AI,
movement, weapons); the spawner's pedestrians and cars are removed to clear the stage
(`e_ai_clear`), the player leaves its car, and what remains is drawn frozen; the HUD is
hidden; at the end the player is put at its actor's last pose, the follow camera cuts back, and
`g_cut_on_event` / `g_cut_on_end` fire the outputs of the `cutscene_event` and
`point_cutscene` entities. A `point_cutscene` may be in another scene than its cutscene: what counts
is the scene the game is in when it plays. The gamestate `story` plays the intro.

Camera limits: no roll, no zoom (the field of view is fixed), pitch within ±80°, and the
draw distance stays 26 m around the camera.

## 9. Entities, classes and loadgroups

How they behave is in [logic.md](logic.md).

### 9.1 An entity

```json
{ "id": "phone_01", "name": "phone", "class": "func_button", "pos": [120, 0.25, 108],
  "object": "phone", "keys": { "once": true }, "disabled": false, "reset": false,
  "outputs": [
    { "on": "OnPressed", "target": "briefing_relay", "input": "Trigger", "delay": 0.5,
      "once": true } ] }
```

- `id`: unique in the scene, loadgroups included. `name` (default: the id): what messages are
  addressed to; several entities may share it.
- `class`: §9.3. Scenery (no class) has no `name`, `keys`, `outputs`, `disabled` or `reset`.
- `object` is optional. Without one, `zone` gives the entity a zone around `pos`, turned by `yaw`:
  `{ "base": [[x, z], …], "bottom": -1, "top": 3 }` (§5.1). `pos` is needed with either.
- `disabled`: starts disabled. `reset`: back to its initial state whenever its scene is entered.

### 9.2 Outputs

- `target`: a name of the same scene, or `"<scene>/<name>"`; `*` stands for anything; also `!player`,
  `"ui/<panel>"` and `"ui/<panel>/<button>"` (§11), `!self`, `!activator` (who started it all: the player or nobody) and `!caller`. Several
  targets are several messages. A name that nothing has is an error.
- `input` and `param`: checked against the target's class. Without `param` the value of the
  output goes along when the types agree.
- A **`text` parameter** is written in place: `"param": "Rejoins Tony au port."`. The compiler cuts
  it at spaces into lines as wide as a subtitle (at most 2), checks it against the font, and adds it
  after the texts of the project (once, however often it is written; it has no `DATA_TEXT_*`).
  `"@<name>"` names a text of the project instead. Without one an optional text is none (-1).
- `delay`: seconds. `once`: sent only the first time.

### 9.3 Classes

The engine's are in `workflow/compiler/src/classes.json`. Every class has the inputs `Enable`,
`Disable`, `Toggle`, `Kill`, `FireUser1`…`4` and the outputs `OnUser1`…`4`.

| Class | Keys | Inputs | Outputs |
|---|---|---|---|
| `logic_relay` | | `Trigger` | `OnTrigger` |
| `logic_auto` | | | `OnMapSpawn` (scene entered, or group loaded) |
| `logic_timer` | `seconds`, `repeat`, `start_on` | `Start` (seconds), `Stop` | `OnTimer` |
| `math_counter` | `initial`, `min`, `max` (both 0: no limit) | `Add`, `Subtract`, `SetValue` | `OutValue`, `OnHitMin`, `OnHitMax` |
| `logic_branch` | `initial` | `SetValue`, `Test` | `OnTrue`, `OnFalse` |
| `logic_loadgroup` | `group` | `Load`, `Unload` | `OnLoaded`, `OnUnloaded` |
| `trigger_multiple` | `activator`, `vehicle` (below), `wait` (0: only when entered) | | `OnTrigger`, `OnStartTouch`, `OnEndTouch` |
| `trigger_once` | `activator`, `vehicle` | | `OnTrigger`, `OnStartTouch` |
| `func_button` | `once` | `Press` | `OnPressed` (USE in its zone) |
| `prop_dynamic` | `hidden`, `solid` | `Show`, `Hide`, `EnableCollision`, `DisableCollision` | |
| `npc_spawner` | `type`, `auto`, `ai`, `run`, `calm`, `object` | `Spawn`, `Remove`, `GoTo`, `Follow`, `FleeFrom`, `Attack` (an entity), `Stay`, `Wander` | `OnSpawn`, `OnDeath`, `OnArrived`, `OnTargetDead` |
| `vehicle_spawner` | `type`, `auto`, `object` | `Spawn`, `Remove` | `OnSpawn`, `OnEntered` |
| `trigger_hurt` | `damage`, `interval` | | `OnStartTouch`, `OnEndTouch` |
| `game_events` | | | `OnActorDied`, `OnPlayerKill`, `OnVehicleHit` |
| `item_pickup` (an object) | `radius` (1 m), `respawn` (seconds, 0: never); the demo's: `weapon`, `ammo`, `health` | | `OnTaken` |
| `func_door` (an object) | `x`, `y`, `z` (metres in the object's axes), `speed` (m/s), `wait` (s, 0: stays open), `open`, `use` | `Open`, `Close`, `Toggle` (opens or closes it, not its listening) | `OnOpened`, `OnClosed` |
| `func_door_rotating` (an object) | `angle` (degrees around its origin, counter-clockwise), `speed` (degrees/s), `wait`, `open`, `use` | the same | the same |
| `ui_panel`, `ui_button` (§11 only) | | `Show` (a text, optional: the panel's `{@}`), `Hide`; `Press` | `OnShow`, `OnHide`, `OnCancel`; `OnPressed`, `OnFocus` |
| `player` (`!player` only) | | `Hurt`, `Heal`, `Die` | `OnDeath`, `OnHurt`, `OnRevived`, `OnEnterVehicle`, `OnLeaveVehicle` |

The triggers react to the player only: `activator` is `player` (default: on foot or driving),
`on_foot` or `in_vehicle` (driving any vehicle); `vehicle` (empty by default) names a
`vehicle_spawner` whose vehicle the player must drive. The player getting into or out of a car
inside a zone leaves the zone for one filter and enters it for the other.

`classes.json` of the assets adds the game's:

```json
{ "format": "quart16.classes", "version": 1,
  "enums": { "actor_type": ["player", "pedestrian"], "vehicle_type": ["car"] },
  "state_data": { "objective": "text", "marker": "entity" },
  "objects": { "player": "required", "corpse": "optional", "car": "vehicles" },
  "texts": ["hud_health"],
  "ui_values": ["health", "ammo"],
  "classes": [
    { "name": "game_text", "value": true,
      "keys": { "text": { "type": "text" }, "seconds": { "type": "fixed", "default": 4 } },
      "inputs": { "Show": "none" }, "outputs": {} } ] }
```

- Types: `none`, `int`, `fixed` (seconds, metres), `bool`, `text`, `scene`, `spawn` (of the scene the
  key `scene` names, else its own), `entity`, `group`, `cutscene`, `event`, `object`, `enum:<name>`,
  `pool_object` (an object of the pool the key `type` names; empty: one is drawn), `pool:<role>`
  (an object of the pool of that role, compiled to its place in the pool from 1; empty: 0).
  An input type ending with `?` may have no parameter (0; a `text`: -1, none). A `text` parameter is
  written in place (§9.2). A key without `default` is required.
- `value`: its entities have a 32-bit value in RAM. `zone`, `object`: they need one.
- An `entity` key may be empty: -1, none. The engine's enum is `activator`; a game's enum cannot
  take its name.
- A class with an engine class's name adds to it; the keys it adds are `DATA_KEY_<CLASS>_<KEY>` too
  (the demo gives `npc_spawner` the keys `weapon` (`pool:weapon`) and `ammo`, what its character
  attacks with, and `item_pickup` those two and `health`, what it gives). The enums name the game's C types, in order
  (the demo asserts that they match). Those of `actor_type` and `vehicle_type` are pools, or the player.

`objects` lists the roles the game's code gives to objects of the project (§3): `required` or
`optional` for one object, `vehicles`, `actors` or `weapons` for a pool with profiles of that kind,
which may be empty; a vehicle whose pool is empty cannot be placed. `texts` lists the texts the code
names: the project must have them. `ui_values` lists the values the code gives to the panels (§11).

### 9.4 Loadgroups

`scenes/<scene>.<name>.group.json` adds entities to a scene; they are absent until the group is
loaded. Others name it `<scene>/<name>`.

```json
{ "format": "quart16.group", "version": 1, "start_loaded": false, "entities": [ … ] }
```

## 10. Gamestates

```json
{ "format": "quart16.gamestate", "version": 1,
  "results": ["done", "failed"],
  "loadgroups": ["test/mission_01"],
  "vars": { "kills": 0 },
  "start": "fight",
  "on": [ { "output": "!player.OnDeath", "do": [ { "finish": "failed" } ] } ],
  "states": {
    "fight": {
      "data": { "objective": "obj_guards" },
      "enter": [ { "send": "test/alarm", "input": "Start", "param": 60 } ],
      "on": [
        { "output": "test/guard_*.OnDeath", "do": [ { "add": "kills", "value": 1 } ] },
        { "var": "kills", "op": ">=", "value": 2, "do": [ "snapshot", { "goto": "leave" } ] } ] },
    "leave": { "on": [ { "after": 5, "do": [ { "finish": "done" } ] } ] } } }
```

- **Machine:** `flags` (only in the ones the project starts: shared by all), `results`, `loadgroups`,
  `vars`, `data`, `on` (rules of every state), `start`, `states`.
- **State:** `run` (a gamestate run on top of this one while in the state), `loadgroups`, `data`
  (keys of `state_data`), `enter`, `exit`, `on`. Only the top of a stack reacts.
- **Rule:** one of `output` (`"<target>.<Output>"`, searched in every scene without one), `var`
  (written; with `op` and `value` a condition), `result` (of `run`; `"*"`: any) or `after` (seconds in
  the state); then `if` (all must hold) and `do`. The state's rules come before the machine's. All
  the ones that answer run, until one changes the state.
- **Conditions:** `{ "flag", "is" }`, `{ "var", "op", "value" }`, `{ "once": "<gamestate>.<result>" }`,
  `{ "never": … }`, `{ "scene" }`. `op`: `==` (default), `!=`, `<`, `<=`, `>`, `>=`.
- **Actions:** `{ "send", "input", "param", "delay" }`, `{ "set", "value" }`, `{ "add", "value" }`,
  `{ "set_flag" }`, `{ "clear_flag" }`, `"snapshot"`, and as the last one, not in `enter` or
  `exit`: `{ "goto" }`, `{ "finish" }`, `"restore"`.

The compiler refuses unknown names, states nothing goes to, gamestates that run themselves or more
than 4 deep, and one that two roots run. A gamestate may only name scenes that are compiled.

## 11. Panels

How they behave is in [ui.md](ui.md).

```json
{ "format": "quart16.ui", "version": 1,
  "type": "menu", "background": "dim", "open": "SELECT",
  "outputs": [ { "on": "OnCancel", "target": "!self", "input": "Hide" } ],
  "widgets": [
    { "type": "rect", "pos": [88, 56], "size": [144, 108], "color": "#101828" },
    { "type": "text", "pos": [160, 64], "text": "Armes", "align": "center" },
    { "type": "button", "id": "slot_1", "pos": [100, 106], "size": [120, 18],
      "text": "{@weapon_name_1} {weapon_ammo_1}", "color": "#303850", "focus_color": "#f0c040",
      "visible": { "value": "weapon_ammo_1", "op": ">", "to": 0 },
      "outputs": [ { "on": "OnPressed", "target": "ui/weapons", "input": "Hide" } ] } ] }
```

- **Panel:** `type` (`menu`, `overlay`), `shown` (there from the start), `outputs` (§9.2). Menu:
  `pause` (default true), `background` (`none`, `dim`, `opaque` with a `color`), `open` (the button
  that shows it while there is no menu: `UP`, `DOWN`, `LEFT`, `RIGHT`, `A`, `B`, `X`, `Y`, `L`, `R`,
  `START`, `SELECT`). Overlay: `order` (the smaller are drawn first).
- **Widgets** are drawn in the order of the file. `pos` in pixels of the 320×222 screen. `visible`:
  there only while a value compares (`op`: `==` by default) with `to`.

| Type | Keys |
|---|---|
| `rect` | `size`, `color`, or `dim` (halves the brightness of what is behind) |
| `text` | `text`, `align` (what of it is at `pos`), `text_color` (white), `color` (a box behind it) |
| `image` | `image`: the name of an `.image.png`, shown pixel for pixel |
| `bar` | `size`, `value`, `max` (full), `color`, `text_color` (behind it) |
| `button` (menus) | `id`, `size`, `text` (centred), `color`, `text_color`, `focus_color`, `focus_text_color`, `disabled`, `outputs` |

- **Texts** are written in the panel. `{name}` is replaced by a value, `{@name}` by the text of the
  project a value numbers (nothing when there is none), `{text:name}` by a text of the project,
  `{@}` by the text the panel was last shown with (§9.2; nothing without one).
- **Images:** any size up to the screen; the pixels under half opacity are transparent; more than 255
  colours are reduced.
- A scene cannot be called `ui`. The entities are named `ui/<panel>` and `ui/<panel>/<button>`, from
  any scene, gamestate or panel; `*` stays within one level.
