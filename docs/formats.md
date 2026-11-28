# tinyengine: source formats for scenes, objects and cutscenes (v1)

**Status: the eight steps of §10 are done** (2026-11-28). The compiler reads `project.json`
(with the `font`, the `texts` and the intro cutscene), its scenes (terrain grids, instances
with props, spawns, camera), the objects (`meshes`, `far_mesh`, `volumes`, `character`,
`impostor`) and the cutscenes; `game.toml`, Tiled and OBJ are gone. The data format is
`src/e_assets.h` version 13. Attachments (§5.4) are not implemented: the compiler rejects
them.

This document is the contract between the compiler, the engine and the owner's future editor
(Hammer-like).

## 1. Decisions

- The editor writes our own **scene** and **object** files. Tiled and OBJ are removed.
- The ground is a **height level** (terrain) used for the base collisions.
- **Objects** are placed on it and add their own collisions. A bridge is an object: its
  collisions take over from the ground. A tunnel is lowered ground under such an object.
- The grid stays, to stream the world, to index collisions and for the PVS.
- Interiors are **other scenes**; the game switches from one to another.
- The game plays **cutscenes** by name, with **subtitles**. There is **no audio**.
- Gameplay stays in C (`game.c`, `g_*.c`). The files carry content and tagged **zones**;
  the code decides what they do.
- The compiler stays and still emits C arrays (`data.c`, `data.h`): C handles pointers and
  the byte order of each target (big-endian Casio, little-endian NumWorks).
- It does one thing: read these JSON files and write those arrays. The sample generator
  (`gen_sample_assets.rs`) and every other example-content tool are removed.

## 2. Layout

```
assets/
  project.json                  global settings and the list of start values
  scenes/<name>.scene.json      one world: terrain materials, environment, placed objects
  scenes/<name>.scene.ground.pgm   terrain: material of each cell (binary PGM image)
  scenes/<name>.scene.heights.pgm  terrain: four corner heights of each cell
  scenes/<name>.scene.flags.pgm    terrain: flags of each cell (optional)
  objects/<name>.object.json    one model: shapes, collisions, zones, LOD
  cutscenes/<name>.cutscene.json  camera, actors, events and subtitles over time
  textures/<name>.png
  fonts/<name>.png              glyph sheet for the text
```

Common rules:

- UTF-8 JSON. Each file starts with `"format"` and `"version"`. Unknown keys are errors.
  The terrain grids are the only non-JSON files: big arrays of bytes, kept out of the JSON so
  that it stays readable (§4.1).
- **Names, never indices.** A file name is the resource name (`[a-z0-9_]+`). The compiler
  assigns indices in alphabetical order; C code only uses the generated `DATA_*` macros
  (an object is a prefab of the engine: `DATA_PREFAB_<NAME>`).
- Units: metres, Y up, X east, Z south. Angles in degrees, counter-clockwise seen from above,
  0 = north (−Z), like `e_angle`. **This differs from today's files**, which are clockwise.
- Colours are `"#rrggbb"`.

## 3. Project file

```json
{
  "format": "tinyengine.project", "version": 1,
  "start": { "scene": "city", "spawn": "start" },
  "player": "player",
  "sun": { "direction": [-0.4, -1.0, -0.3], "ambient": 0.35 },
  "materials": {
    "road":     { "texture": "road" },
    "sidewalk": { "texture": "sidewalk" },
    "grass":    { "color": "#5b8c3a" },
    "lamp":     { "color": "#fff0c0", "unlit": true }
  },
  "budget": { "flash_kb": 512, "max_tris_per_object": 256, "max_verts_per_object": 512 },
  "font":  { "image": "default", "glyph": [6, 9], "chars": " !?ABC…abc…éèàç…" },
  "texts": { "hud_health": "Vie", "weapon_pistol": "Pistolet" }
}
```

- Scenes and objects are found by scanning their folders.
- A material has exactly one of `color` or `texture`; `unlit` and `no_fog` are optional
  (`E_MAT_UNLIT`, `E_MAT_NO_FOG`). At most 256 materials.
- Textures: PNG, power-of-two sides from 8 to 128; alpha below 128 is transparent.
- The materials named `road` and `sidewalk` keep their meaning for the traffic and the
  pedestrians.
- `"extends": "project.json"` starts from another project file: its top-level keys are
  replaced by those of this one (whole values, no deep merge). The small test map is
  `test.project.json`, which extends `project.json` and changes `start`, so both builds have
  the same objects, materials and `DATA_*` values.
- `start.cutscene` (optional): a cutscene of the start scene that the game plays when it
  starts (`DATA_INTRO_CUTSCENE`).
- `font` and `texts`: see section 7. `texts` maps a name to a string; the game reads it as
  `DATA_TEXT_<NAME>`. Texts need a font.
- `"scenes": [...]` lists the scenes to compile (default: every file of `scenes/`); the start
  scene must be one of them. `project.json` lists `["city"]`, `test.project.json`
  `["test", "test_room"]`.

## 4. Scene file

```json
{
  "format": "tinyengine.scene", "version": 1,
  "size": [128, 128],
  "pvs": true,
  "roads": true,
  "environment": {
    "sky": "#8cb8e0",
    "fog": { "enabled": true, "start": 12, "end": 26, "color": "#8cb8e0" }
  },
  "terrain": { "materials": ["road", "sidewalk", "grass"] },
  "spawns": { "start": { "pos": [131.0, 108.0], "yaw": 270 } },
  "instances": [
    { "id": "shop_01", "object": "shop", "pos": [120.0, 2.0, 96.0], "yaw": 90,
      "props": { "price_level": 2 } }
  ]
}
```

The grids of the terrain are in the files `city.scene.ground.pgm`, `city.scene.heights.pgm`
and `city.scene.flags.pgm` next to the scene file (§4.1).

- `pvs` (default true): compute the potentially visible sets of the chunks.
- `roads` (default true): build the road graph from the cells of the material `road`.
- `environment`: `sky` (default `#8cb8e0`) and `fog` (`enabled`, `start` 12, `end` 26 at
  most, `color` defaulting to the sky).
- `spawns` (at least one): `pos` is `[x, z]` (standing on the terrain) or `[x, y, z]`; `yaw`
  in degrees. Sorted by name they are `e_game_data.spawns` (`DATA_SPAWN_<SCENE>_<NAME>`); the
  default one (`spawn_pos`) is the project's start spawn in the start scene, else `start`,
  else the first.
- `camera` (optional): `{ "distance": 3 }`, the follow camera's distance in metres in this
  scene (0.5 to 20; the game's default is 4.5 m), for small interiors.

### 4.1 Terrain

- Cells are 2 m. `size` is in cells, each side a multiple of 16 (one chunk), at most 1023
  chunks.
- The grids are **binary PGM images** (Netpbm `P5`, maximum value 255, one byte per pixel),
  so that any image tool can show them and the future editor writes them with a few lines.
  Rows go west to east, from the north row to the south row. The header may hold `#`
  comments.
  - `<name>.scene.ground.pgm`, `size[0]` × `size[1]` pixels: the cell's index into the
    scene's `terrain.materials`.
  - `<name>.scene.heights.pgm`, **twice** as wide and twice as high: each cell is a 2 × 2
    block of pixels holding its corners, `nw ne` on the first row and `sw se` on the second,
    in 0.25 m steps (0–255). A flat cell has four equal pixels; seen as an image, the file is
    the height map.
  - `<name>.scene.flags.pgm`, `size[0]` × `size[1]`: the flags below. Optional: without the
    file every flag is 0.
  - Another size, a missing ground or heights file, or a value out of range is an error.
- `heights`: **four corner heights per cell**, `[nw, ne, sw, se]`, in 0.25 m steps (0–255).
  - The editor welds the corners of neighbouring cells by default (smooth slopes, like a
    Hammer displacement) and can separate them (kerb, cliff).
  - A cell is two triangles split along the NW–SE diagonal. With `u` east and `v` south in
    `[0, 1]`:
    - `u >= v`: `h = nw + (ne - nw) u + (se - ne) v`;
    - otherwise: `h = nw + (se - sw) u + (sw - nw) v`.
  - Where two neighbours' shared edges differ, the engine draws the vertical face between
    them (two triangles when the edges cross).
  - A sloped top is drawn as two perspective-correct textured triangles (one texture repeat
    per cell, like the flat tops), each with its own light and fog level. Flat cells keep
    the fast floor path.
  - A triangle rising more than 45° makes the cell steep: a wall going up, walkable going
    down or across. The camera ray sees a sloped cell as a column of its highest corner.
- `flags`: `1` = do not draw the cell (an object covers it). Optional (default all 0).
  `E_CELL_SOLID` and `E_CELL_STAIR` disappear: walls come from objects, stairs from slopes.
  Water stays reserved.
  - `2` (solid) was removed at step 4: walls are the objects' volumes.
  - `4` (stair) was removed at step 3: the compiler asks for corner heights instead. The
    ramps of the city and the test map became sloped cells.
- The map border is a wall.
- To leave room for digging, the editor should create new terrain at height 16 (4 m).

### 4.2 Instances

- `id`: unique in the scene and **stable** (the editor never renumbers). C code reaches a
  named instance through `DATA_INSTANCE_<SCENE>_<ID>`: its index in
  `e_game_data.instances`, numbered chunk after chunk (`e_world_instance` gives its
  position).
- `pos`: the object's origin, absolute metres. `yaw`: any angle. `pitch` and `roll`
  (optional, degrees, assets version 8) tilt it: R = Ry(yaw) Rx(pitch) Rz(roll), each
  right-handed (pitch > 0 raises the −Z front, roll > 0 the +X side). An object with blocking
  volumes or zones cannot be tilted (they are upright prisms). No scale.
- `props`: integer values, or references `"scene:<name>"`, `"spawn:<name>"` and
  `"text:<name>"` (a text of the project file, §7; it becomes `DATA_TEXT_<NAME>`), which the
  compiler turns into indices (a spawn is looked up in the scene given by the same props).
  Keys become `DATA_PROP_<KEY>` (alphabetical), read with `e_world_prop`. Values are 32-bit
  integers; `"scene:<name>"` becomes the scene's index (`DATA_SCENE_<NAME>`) and
  `"spawn:<name>"` the spawn's index in it (`DATA_SPAWN_<SCENE>_<NAME>`). Free strings are not
  prop values: put them in `texts`.

## 5. Object file

```json
{
  "format": "tinyengine.object", "version": 1,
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

The origin and the −Z front are whatever the editor puts there (no automatic pivot).
`attachments` are not implemented yet: the list must be empty.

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
- The faces of the drawn volumes join the object's mesh, after its `meshes`. An object
  needs something drawn (a mesh, or a `solid` or `detail` volume).
- The `solid` and `collision` volumes also hide what is behind them for the PVS where they
  stand on the terrain, like the `occluder` ones.
- A city building made of a free mesh has a `collision` volume of its footprint (the
  converted city does so: 336 volumes, about 25 KB of flash).

| Role | Drawn | Blocks | Other |
|---|---|---|---|
| `solid` | yes | yes | walls, floors, ramps, bridge decks |
| `detail` | yes | no | decoration |
| `collision` | no | yes | simple shape around a free mesh |
| `zone` | no | no | has a `tag` (`DATA_TAG_<TAG>`, numbered from 1 in alphabetical order) |
| `occluder` | no | no | hides what is behind it, for the PVS |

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

- Coordinates are metres **from the object's origin**, as the editor shows them, within
  ±128 m (stored in 8.8 fixed point, 1/256 m).
- `v` lists vertex numbers of a **convex** polygon, **counter-clockwise seen from outside**.
- `material`: a name of the project file. A textured face adds `uv`, one `[u, v]` per vertex,
  in **texture repeats**: `[0, 0]` is the top left corner of the image, `[1, 1]` its bottom
  right corner, `v` grows downward, and `[4, 1]` repeats the image 4 times across.
  An untextured face ignores `uv`.
- `double_sided` is optional, false by default.
- The compiler triangulates each face as a fan around its first vertex, and computes the
  normals and the lighting. All the meshes of an object are merged into its full mesh.
- Engine limits: 1024 vertices and faces per mesh. A character should use a few dozen.

### 5.3 LOD

- `lod`: `[full, far, impostor]` maximum depths in metres, increasing, the last at most 26.
  The engine uses the same rule for placed instances and for the objects the code draws
  (`e_draw_prefab`):

  | Depth | Drawn |
  |---|---|
  | below `full` | the full mesh (an animated character: its posed parts) |
  | below `far` | the far mesh, if there is one |
  | below `impostor` | the sprite (`impostor`, upright objects only), else a box |
  | beyond | nothing |

  Without a far mesh the impostor level starts at `full`.
- `far_mesh` (optional): authored far version, same shape as one entry of `meshes`, inside
  the full bounds. Without it the compiler generates a box in the object's mean colour when
  the full mesh has more than 12 triangles and `far > full`. `"far_mesh": "none"` asks for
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

Named points used by the code: `{ "name": "hand_r", "part": "arm_r", "pos": [x, y, z],
"yaw": 0 }` (`part` only for characters). Examples: weapon in hand, driver seat, car door.

### 5.5 Characters

A character is an object with a `character` section; its meshes are grouped in rigid parts
(assets version 9).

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
  listed before it (none: a root, hanging from the origin). At most 16 parts.
- Angles are `[pitch, yaw, roll]` in degrees around the joint (R = Ry(yaw) Rx(pitch) Rz(roll),
  as for a tilted instance: pitch > 0 swings a hanging leg forward); a part left out of a key
  is at rest. The engine interpolates them between two keys, the short way round; a looping
  animation goes from its last key back to its first at `duration` (at most 65 s). Key times
  increase from 0 up to `duration`.
- All the parts at rest are also the object's full mesh, with its far mesh and box: the
  engine poses the parts only for an object drawn with an animation at the full level
  (`e_draw_prefab_anim`); placed instances stand in the rest pose.
- C: `e_draw_prefab_anim(e, prefab, pos, yaw, anim, time)`, `e_character_anim(d, prefab,
  "walk")`, `DATA_ANIM_<OBJECT>_<NAME>`. The game's player and pedestrians are 6-part
  characters (torso, head, arms, legs) with `idle`, `walk` and `run`, picked by their speed
  (`g_characters_draw`). They go from the parts straight to their sprites (`lod`
  `[12, 12, 26]`): 8 directions (5 stored), an idle frame, 3 walk and 2 run frames, a 16 KB
  atlas each.

## 6. Cutscene file

`e_cutscene_play(e, DATA_CUTSCENE_INTRO)` starts `cutscenes/intro.cutscene.json` (the demo
game calls `g_cutscene_play`, §8.4). No file is read while the game runs: the compiler turns
each cutscene into constant C arrays (`e_cutscene`), and its name into a constant. The same
structs can be written by hand in C and played with `e_cutscene_play_data`.

```json
{
  "format": "tinyengine.cutscene", "version": 1,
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
- Times are seconds from the start, from 0 to `duration` (at most 3600); each list is sorted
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
    is drawn with the project's `player` object, the game hides its own, and the pose it ends
    with is where the player is afterwards.
- `events`: names the game reacts to in C (`DATA_EVENT_<NAME>`, alphabetical over the
  compiled cutscenes), like zone tags. Several may share a `t`.
- `subtitles`: see section 7. `speaker` is optional. Each one has **exactly one** of
  `duration` (it must end by the cutscene's `duration`) or `"wait": true`. Two subtitles may
  not overlap, nor share a `t`.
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
- The compiler stores the glyphs sorted by code point, 1 bit per pixel (one byte per row:
  1.6 KB of flash for the 145 glyphs of `default`, their code points and the texts of the
  game).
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
after the sky fill), before `present`: at most 24 lines or rectangles and 256 characters per
frame. `e_text_width` measures a string.

**Subtitles** sit at the bottom, on a plain black box so that they stay readable: the
speaker on its own line in yellow, then the text. The compiler wraps each text at its spaces
in at most two lines (49 characters of the 6 px font; a no-break space holds words together,
`\n` forces a break) and **fails when it does not fit**.

## 8. Runtime behaviour

### 8.1 Collisions

- A character, and later the limbed characters of §5.5, collides as a **square box**: a
  footprint of side `2 * half_w` aligned with the world axes, whatever its yaw, and a height
  (`e_body`, as today). It does not turn with the character, so turning never pushes it into
  a wall. The step limit stays 0.5 m.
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
  at any height): the game uses it for the camera and for the cells the AI may walk to.
- A terrain triangle steeper than 45° counts as a wall.
- The ends of a bridge must meet the ground within the step limit.
- The camera and the weapons raycast against the terrain and the blocking volumes.
- The compiler lists, for every cell, the volumes that overlap it. The list stays in flash,
  and collisions use it whatever the PVS says: hidden objects still block.

### 8.2 Zones

The engine answers "which zones contain this point?" (`e_world_zones_at`: inside the base,
between the bottom and the top), each result giving the tag and the instance, hence its
`props` (`e_world_prop`) and its position (`e_world_instance`). The game reacts in C. A door, for instance, is a zone tagged
`door` on an instance with `"to_scene": "scene:shop"` and `"to_spawn": "spawn:entrance"`.

### 8.3 Scenes

- All scenes are in flash. Each is an `e_game_data` sharing the textures, materials, meshes
  and prefabs; `scenes` lists them all (`g_scenes`, `DATA_SCENE_*`), the start scene being
  `g_game_data` and the others `g_scene_<name>`. `e_set_scene` repoints the world and the
  renderer (fog and light constants, active chunks, no pending dynamic object): no loading
  time, no extra RAM.
- The engine only changes the world. The game decides what follows: `g_scene_switch` (game.c)
  keeps **only the player's state** (health, weapons and ammo; out of its car first) and
  removes every other character, every car, the AI and the impacts; the AI starts again in
  the new scene, and the camera snaps behind the player at the scene's distance.
- **Doors** (game.c): a `zone` tagged `door` on an instance with the props `to_scene` and
  `to_spawn`. The player on foot inside it pressing USE goes there at the end of the frame
  (a door wins over entering a car). The test project has one each way between `test` and
  `test_room` (object `door`); the city has none yet. The code is compiled in only when the
  data has `DATA_TAG_DOOR`, `DATA_PROP_TO_SCENE` and `DATA_PROP_TO_SPAWN`.
- Sun and ambient light are global (face light is precomputed by the compiler).
- Fog and sky are per scene. The shade table includes the fog colour, so **each different fog
  colour costs one more table, up to 64 KB of flash** (13 KB for the city's palette). A scene
  without fog adds none: it shares the start scene's table.
- Roads are derived per scene from the `road` cells, with today's constraints (straight, at
  most 8 cells wide, rectangular junctions).

### 8.4 Cutscenes

The **engine** plays them (`src/e_cutscene.*`, API in `e_engine.h`), so that every game gets
them:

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
  They do not take the character and car slots of the demo game.

The **game** decides the rest. The demo game's `g_cutscene.c`: the world stands still (AI,
movement, weapons); the AI's pedestrians and cars are removed to clear the stage, the player
leaves its car, and what remains is drawn frozen; the HUD is hidden; at the end the player
is put at its actor's last pose, the follow camera snaps back, and `g_cut_on_event` /
`g_cut_on_end` hold the reactions. `g_init` plays the intro.

Camera limits: no roll, no zoom (the field of view is fixed), pitch within ±80°, and the
draw distance stays 26 m around the camera.

## 9. Impact on the code

| Part | Change |
|---|---|
| `compiler/` | new readers (replace `manifest.rs`, `map.rs`, OBJ loading), volume → mesh, per-cell volume lists, scenes, one shade table per fog colour, later the impostor renderer |
| `e_assets.h` | version 6 (step 4): `e_volume` (36 B and 8 B per point), `e_volref` lists of the volumes over each chunk (6 B each), `e_prop` (8 B), `e_game_data.instances`. Version 5 (step 3): `e_cell` stays 4 bytes; a sloped cell has `E_CELL_SLOPED` and its `slope` byte indexes the chunk's `e_slope` table (4 corners and the light of its 2 triangles, 6 bytes, at most 256 per chunk), so flat terrain costs nothing more (city: +400 B). Later: volumes, zones, props, an array of scenes |
| `e_world` | sloped floors, volume collisions, ceilings, zone queries, scene switch |
| `e_rendering` | sloped terrain triangles and side faces; flat cells keep the fast floor path |
| PVS | occluder volumes replace the solid cells; the eye levels are absolute heights today and must follow the ground. It gains about 7% now, so it may be switched off at first |
| Game | box collisions against the volumes for cars and characters, floor under each car, scene changes, `g_cutscene.c` |
| Text | version 12 (step 7): `e_font`, `e_game_data.font` / `texts`, `compiler/src/font.rs`, the 2D layer `e_text.*` drawn by the renderer, the HUD `g_hud.c` |
| Cutscenes | version 13 (step 8): `e_cutscene` and its tracks, `compiler/src/cutscene.rs`, the player `e_cutscene.*`, the game's side `g_cutscene.c` |

Sloped textured ground cannot use the horizontal-span rasterizer: it uses the
perspective-correct textured triangles (exact every 16 pixels), which cost more than a flat
floor. **Measure on the Casio** before building much content on slopes (no slope is drawn
in the city today: its ramps are covered by the ramp object).

## 10. Order of work

1. Fix this document. **Done.**
2. New readers, flat terrain only, same game. The current city, test map and models are
   converted to JSON once, with a throwaway script, because the game and the C tests need
   them. The cell flags `solid` and `stair` stay accepted until steps 3 and 4 replace them.
   Then remove the TMX, OBJ and TOML readers, their files and `gen_sample_assets.rs`.
   **Done**: frames byte-identical (`tests/bench_city.c` hashes and every test frame).
3. Terrain with four heights; stair cells become slopes. **Done**: frames of the city and
   of every test unchanged; `test_rendering` draws a hill and crossing edges, without holes.
4. Volume collisions and zones; solid cells become volumes of their buildings. **Done**:
   the solid cells of the city became the buildings' `collision` volumes and the terrain under them the ground (the
   game behaves the same: with the old heights kept under the buildings, every frame is
   identical; with the ground, 1 to 5 pixels of 71 040 change in some test frames, where the
   floors are cut into other triangles). `test_world` covers bridges, ramps, ceilings, a
   turned wall, the ray, zones and props.
5. Scenes. **Done**: every scene compiles to an `e_game_data` (assets version 7), doors
   switch between them (`g_scene_switch`), `test_scenes` walks through both doors; the city
   is unchanged (bench hashes 73e8daf0, a33569fc).
6. Characters and impostors (a hard-coded prototype can be measured before this).
   **Characters done** (assets version 9, after object tilt in version 8): the player and the
   pedestrians walk and run on 6 parts. Heap: persistent 54.8 KB (+5.6 KB for the 96 dynamic
   objects), frame peak ~74 KB of 140 KB; NumWorks static RAM 4 048 B free; N0120 emulator
   49.5 fps (51.3 before). Casio Graph 90+E (TinyBench, measured by the owner): 24.0 fps at
   191 MHz and 14.4 at 117 MHz (25.5 and 15.3 after T10, before the formats work), see
   `platform/casio/README.md`. **Impostors done** (version 10): far characters are animated
   sprites instead of boxes; the dynamic objects shrink to 40 B (a union, rotations in 2.14),
   so the persistent heap is 52.5 KB; N0120 emulator 48.5 fps. Not measured on the Casio.
   Step 6 is done.
   **One draw call** (version 11): `impostor` belongs to any object and the renderer picks
   every level, for placed instances too; `e_draw_character` became `e_draw_prefab_anim`. A
   character takes one dynamic object (28 B, 28 of them), so the persistent heap is 48.6 KB;
   N0120 emulator 49.3 fps. Not measured on the Casio.
7. Text drawing (independent: it can come earlier). **Done** (assets version 12): font,
   text table, 2D layer, and a HUD (health, weapon; frame rate and position in the debug
   camera). Frames without the 2D layer are byte-identical; the layer takes 544 B of the
   persistent heap (49.2 KB now), NumWorks static RAM is unchanged, N0120 emulator 48.7 fps
   (49.1 before). Not measured on the calculators.
8. Cutscenes and subtitles (after 6 and 7). **Done** (assets version 13): the engine player
   and its API, the compiler, an intro in the city and a test cutscene. With the intro off,
   the benchmark frames are unchanged. 112 B more of persistent heap (49.3 KB), 4 B more of
   NumWorks static RAM, 0.6 KB of flash for the intro. N0120 emulator: 51.5 fps during the
   intro. Not measured on the calculators.

## 11. Open questions

- Decided at step 5: only the player's state follows into another scene; the camera
  distance is set per scene. Still open: per-zone camera settings, and whether interiors need
  their own light instead of the global sun (it would mean one more precomputed light per
  face and scene).
- Pedestrians and traffic on bridges need objects to declare sidewalks and lanes (not in
  version 1).
- Text outside cutscenes: decided at step 7, a `texts` table in the project file, with
  `"text:<name>"` props.
