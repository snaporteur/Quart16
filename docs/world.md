# World

The world is the map of the current scene: a grid of cells, objects placed on it with their
own collisions and zones, and a road graph. It is read in place from flash
(`src/engine/world/`). The authoritative rules are in `e_world.h`, `e_roads.h` and
`e_assets.h`; the source files that produce the data are in [formats.md](formats.md).

## Grid

| Item | Value | Constant |
|---|---|---|
| Cell | 2 m × 2 m | `E_CELL_SIZE` |
| Height unit | 0.25 m, one byte: 0 to 63.75 m | `E_HEIGHT_STEP` |
| Chunk | 16 × 16 cells, 32 m × 32 m | `E_CHUNK_CELLS`, `E_CHUNK_SIZE` |
| Active window | 3 × 3 chunks around the camera, 5 × 5 in the far view | `E_ACTIVE_CHUNKS_SIDE`, `E_FAR_CHUNKS_SIDE` |
| Map size | whole chunks; the compiler accepts up to 1 023 chunks per scene | |

Axes are those of the whole project: X east, Z south, Y up. Cell (cx, cz) covers
X in [2 cx, 2 cx + 2) and the same for Z; chunk (cx, cz) is
`chunks[cz * chunks_w + cx]` and its cell (x, z) is `cells[z * 16 + x]`.

An `e_world` holds only the map size and the pointers of the active window (9, or 25 entries when `E_FAR_VIEW` is compiled). The engine
owns one (`e_engine_world`); `e_world_init` and `e_world_update_active` are the only functions
that write it, so everything else takes a `const e_world *`.

### Active chunks

`e_world_update_active(w, x, z)` makes the active set the 3×3 square of chunks centred on the
chunk of (x, z), clipped to the map: 9 chunks inside, 6 on an edge, 4 in a corner. It costs
nothing while the centre chunk is unchanged. The renderer calls it with the camera position
every frame. Collisions and queries do **not** depend on the active set: they read the map
wherever they are asked.

Nothing is copied or decompressed, so the engine's RAM does not depend on the map size
(`test_city` and `test_rendering` check it). Chunk compression is reserved in the format
(`E_CHUNK_COMPRESSED`) and not implemented: the demo city's chunks take 75 KiB of flash,
while a cache of decompressed chunks would cost more than 10 KB of RAM, the scarcer
resource.

## Cells

A cell is 4 bytes: `height`, `ground` (a material index), `flags` and `slope`.

| Flag | Meaning |
|---|---|
| `E_CELL_NO_FLOOR` | the top is not drawn: an object covers it |
| `E_CELL_SLOPED` | the four corners differ; `slope` indexes the chunk's `e_slope` table |
| `E_CELL_STEEP` | a triangle of the slope rises more than 45°: a wall when going up |
| `E_CELL_SOLID` | an impassable column up to `height`; only the map border and hand-built maps use it: compiled maps get their walls from objects |
| `E_CELL_WATER` | water (scene flag 8): feet at most `E_WATER_REACH` (1/8 m) above its top are in it (`e_world_in_water`); actors drown, vehicles sink ([gameplay](gameplay.md#actors)); drawn with its material |

Outside the map, `e_world_cell_at` returns a **border cell**: solid, 63.75 m high. Movement
treats it as blocking at any height.

The generated macros `DATA_GROUND_<NAME>` give the value of `ground` for each terrain
material, for code that asks what it stands on.

### Slopes

A sloped cell stores its corner heights (north-west, north-east, south-west, south-east) in
the chunk's slope table (at most 256 per chunk, 6 bytes each, with the precomputed light of
its two triangles), and its `height` is the highest corner. The surface is two triangles split
along the north-west / south-east diagonal; with u east and v south in [0, 1] across the cell:

- u ≥ v: `h = nw + (ne − nw) u + (se − ne) v`
- u < v: `h = nw + (se − sw) u + (sw − nw) v`

`e_world_slope_at` returns the corners and `e_slope_eval` the height at a point. Only sloped
cells use the table: flat terrain costs its 4 bytes per cell and nothing more.

## Volumes

Objects placed in a scene add collisions and zones as **volumes**: prisms with a convex base
of 3 to 8 points seen from above, between a bottom and a top plane (flat or inclined). The
compiler turns each object's volumes into world-space `e_volume` structures (36 bytes plus
8 per point), and every chunk lists the volumes over its cells (`e_volref`, 6 bytes, with the
cell rectangle covered). Drawn volumes are also part of the object's mesh; collisions never
use meshes.

| `flags` | Role in the object file | Effect |
|---|---|---|
| `E_VOL_BLOCKS` | `solid`, `collision` | blocks movement and the raycast |
| `E_VOL_ZONE` | `zone` | found by `e_world_zones_at`; never blocks |

Placed objects that carry blocking volumes or zones must be upright (no pitch or roll).
Volumes work whether or not the visibility sets hide their object.

## Movement

A moving thing is an `e_body`: a square footprint of side `2 × half_w` aligned with the world
axes, whatever its heading (turning never pushes it into a wall), feet at `y`, `height` tall,
with a vertical speed.

`e_world_move_box(w, body, dx, dz, dt)`:

1. splits the horizontal move into sub-steps of at most 1 m per axis, so no wall is skipped;
2. in each sub-step moves along X, then along Z. When the destination is blocked, the body
   stops flush against the obstacle and keeps moving on the other axis (it slides). Otherwise,
   if the highest floor under it is above its feet, it steps up onto it;
3. applies gravity (9.81 m/s²): a body below the highest floor under it lands; a body that was
   on the ground and is not moving up sticks to a floor up to 0.5 m below (walking down slopes
   and stairs); otherwise it is in the air. A rising body stops under a ceiling.

What blocks, with `E_STEP_MAX` = 0.5 m:

| Obstacle | Blocks when |
|---|---|
| Flat cell | its top is above feet + 0.5 m |
| Sloped cell | its surface inside the footprint is above feet + 0.5 m |
| Steep cell | its surface inside the footprint is above the feet at all |
| Map border | always |
| Blocking volume with its bottom at or above the head | never: the body walks under it |
| Blocking volume with its top above feet + 0.5 m | yes, over the part of its base the footprint covers |
| Lower blocking volume | no: its top is a floor |

So a bridge deck is a volume one walks onto from its ends and under from the road below. A
body that starts inside an obstacle can still move out of it.

| Query | Returns |
|---|---|
| `e_world_cell_at`, `e_world_cell_at_pos` | a cell (the border cell outside) |
| `e_world_height_at(w, x, z)` | the highest surface at a point: terrain or the top of a blocking volume, at any height |
| `e_world_floor_under(w, x, z, half_w)` | the highest floor under a footprint, at any height |
| `e_world_floor_at(w, x, z, half_w, y)` | the floor for feet at `y`: volumes count only up to `y` + 0.5 m |
| `e_vplane_eval` | the height of a volume's bottom or top plane at a point |

Vehicles do not use `e_world_move_box`: they probe several footprints with
`e_world_floor_under` ([gameplay.md](gameplay.md#vehicles)).

## Raycast

`e_world_raycast(w, from, to, &t)` casts a segment through the world and returns 1 with the
fraction `t` (16.16) of the first hit, or 0 with `t = 1`.

- **Cells:** a digital differential walk over the crossed cells; a cell is hit where the
  segment goes strictly below its top (a sloped cell counts as a column of its highest
  corner; the border counts too). Crossings are compared with 64-bit cross products, so the
  walk is exact, with no division per cell.
- **Blocking volumes** over the segment's bounding box are intersected with their prism
  (Cyrus–Beck). A segment that starts inside one hits at 0.

The follow camera and the demo's weapons use it. Its cost grows with the length of the segment
and with the volumes in its bounding box.

## Zones, instances and properties

Zones are how the data tells the code where something happens (a shop, a door, a mission
area). The engine answers; the game decides what to do.

- `e_world_zones_at(w, point, out, max)` lists the zones containing a point (inside the base,
  between bottom and top). It returns how many there are, which may exceed `max`. Each result
  has the tag (`DATA_TAG_<TAG>`, from 1) and the instance that carries it.
- `e_world_prop(w, instance, DATA_PROP_<KEY>, &value)` reads an integer property of an
  instance, set by `props` in the scene file. References such as `"scene:<name>"`,
  `"spawn:<name>"` and `"text:<name>"` are compiled to the matching index. A binary search.
- `e_world_instance(w, i, &pos)` returns an instance and its world position. It searches the
  chunks: do not call it every frame for many instances. `DATA_INSTANCE_<SCENE>_<ID>` names an
  instance placed in a scene.

Entities with a class ([logic.md](logic.md)) can hide their instance and their volumes: `e_world.ents`.

## Scenes

Every scene of a project is its own `e_game_data` (`g_game_data` for the start scene,
`g_scene_<name>` for the others, all listed in `g_scenes`, indexed by `DATA_SCENE_<NAME>`),
sharing the textures, materials, meshes and prefabs. Interiors are scenes.

`e_set_scene(e, scene)` points the world and the renderer at another one: new fog and light
constants, the active chunks around its default spawn, queued objects dropped, any cutscene
ended. Nothing is loaded or allocated. The game moves its actors and camera itself
(`e_play_reset`, `e_follow_cam_set_scene`).

## Road graph

The compiler makes a graph from the scene's traffic file ([formats.md](formats.md#43-traffic)),
stored in `e_game_data.roads` (`NULL` without the file).

- A **node** is where roads meet, bend or stop. Its radius is the junction.
- A road has up to two straight **lanes** per direction, at any angle. A lane starts and stops at the
  radius of its nodes; the driver crosses the junction on its own.
- The **exits** of a lane are the lanes it may go on to. The **routes** give, for a lane and a node,
  the exit that leads there the soonest: going somewhere costs one byte read per junction.
- The **lists of the chunks** give the lanes over each chunk, for the queries and the spawner.
- Positions are unsigned 1/16 m, directions unit vectors in Q14, headings `e_angle`. 12 bytes per
  node, 32 per lane, 2 per exit, 1 per lane and node: 13 254 B for the demo city.

Queries (`e_roads.h`), all without state or allocation:

| Query | Use |
|---|---|
| `e_road_nearest_lane` | once, on spawn or when lost: the closest lane heading within 60° |
| `e_road_lane_info_get`, `e_road_lane_point` | the geometry of a lane, a point along it |
| `e_road_exit_count`, `e_road_next_lane` | pick the next lane at the end node |
| `e_road_lane_towards` | the next lane to reach a node |
| `e_road_chunk_lanes`, `e_road_lane_height` | the lanes of a chunk, the height of a lane |
| `e_road_turn` | straight, left, right or U-turn, for the speed |

The pedestrians need no graph: two bits of `e_cell.flags`, `E_CELL_WALK` and `E_CELL_CROSSING`,
come from the scene's walk grid.

## Visibility sets

The potentially visible sets stored with each chunk belong to rendering
([rendering.md](rendering.md#1-culling)). The compiler treats the cells covered by hiding
volumes (`solid`, `collision`, `occluder`) that stand on the ground as opaque columns.
