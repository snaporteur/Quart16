/*
 * e_world.h - the cell grid: cell access, ground height, active chunks, box
 * movement with collisions, and the camera raycast (task T6).
 *
 * The world is the e_game_data map of e_assets.h, read in place. Axes and units
 * are those of e_assets.h: right-handed, Y up, X east, Z south, metres in e_fx;
 * a cell is E_CELL_SIZE (2 m) square, its height is in E_HEIGHT_STEP (0.25 m)
 * units, and a chunk is E_CHUNK_CELLS x E_CHUNK_CELLS cells. Cell (cx, cz)
 * covers X in [cx * 2 m, (cx + 1) * 2 m) and Z likewise.
 *
 * There is no global state: an e_world is owned by the caller (typically in the
 * persistent arena) and is only written by e_world_init and
 * e_world_update_active. Everything else takes a const e_world *.
 *
 * ---------------------------------------------------------------------------
 * The grid as a height field
 * ---------------------------------------------------------------------------
 * Every cell is a column from the ground up to its top. Collisions and the
 * raycast never look at instances (e_assets.h), only at the cells.
 *
 * Top of a cell: height * E_HEIGHT_STEP metres, whatever its flags (a SOLID cell
 * is a wall of that height, any other cell a floor at that height; WATER and
 * NO_FLOOR change nothing here).
 *
 * Outside the map, e_world_cell_at returns a border cell: SOLID, height 255
 * (63.75 m), so the map edges are walls for the raycast. e_world_move_box
 * treats the border as blocking at any height.
 *
 * Stairs (E_CELL_STAIR): the walkable surface is a plane sloping along one axis,
 * so that walking up a staircase is smooth. The rule:
 *   1. For each side of the cell (west/east along X, north/south along Z), the
 *      edge height e is:
 *        - (h + hn) / 2 if the neighbour on that side is a STAIR cell that
 *          connects (see below): the two stair cells meet half way;
 *        - hn           if the neighbour connects but is not a STAIR: the ramp
 *          meets that floor flush;
 *        - h            otherwise (a wall, a cliff, the map border: no slope).
 *      A neighbour connects when it is not SOLID and |hn - h| <= E_STEP_MAX,
 *      where h is this cell's top and hn the neighbour's.
 *   2. The slope axis is the one whose two edges differ the most,
 *      |e_east - e_west| against |e_south - e_north|; X wins ties.
 *   3. Across the cell the surface goes linearly from the low-side edge to the
 *      high-side edge along that axis and is constant along the other one.
 * The surface is continuous between two stair cells and between a stair and the
 * flat floor it connects to. It only depends on the cell and its 4 neighbours.
 * The raycast does not use it: for the ray a stair cell is a column of its
 * stored height (the camera does not need ramps).
 */
#ifndef E_WORLD_H
#define E_WORLD_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"
#include "e_math.h"

/* log2 of the cell and chunk sizes in e_fx units (2 m = 1 << 17). */
#define E_CELL_SHIFT  17
#define E_CHUNK_SHIFT (E_CELL_SHIFT + 4)

/* Height of the border cell returned outside the map, in E_HEIGHT_STEP units. */
#define E_WORLD_BORDER_HEIGHT 255u

/* One entry of the active chunk set. `cells` is what the renderer reads: the
 * chunk's own cells in version 1, a decompressed copy once chunks are packed. */
typedef struct e_world_active {
    const e_chunk *chunk;
    const e_cell  *cells;
    int16_t        cx, cz;   /* chunk coordinates */
} e_world_active;

typedef struct e_world {
    const e_game_data *data;
    int32_t chunks_w, chunks_h;   /* map size in chunks */
    int32_t cells_w, cells_h;     /* map size in cells */
    e_fx    size_x, size_z;       /* map size in metres */

    /* Active chunk set: the chunks of [x0, x1) x [z0, z1), row-major. */
    int32_t active_x0, active_z0, active_x1, active_z1;
    uint32_t active_count;
    e_world_active active[E_MAX_ACTIVE_CHUNKS];
} e_world;

/* A moving box: square footprint of side 2 * half_w centred on (x, z), feet at
 * y, `height` metres tall. vy is the vertical speed in m/s (positive up). */
typedef struct e_body {
    e_fx x, y, z;
    e_fx vy;
    e_fx half_w;    /* > 0 */
    e_fx height;    /* not used by the grid collisions (no ceilings) */
    uint8_t on_ground;
} e_body;

/* Sets up a world reading `data` in place. The active set starts empty: call
 * e_world_update_active before rendering. The map must be uncompressed
 * (chunk compression, E_CHUNK_COMPRESSED, is not implemented: the 256 m sample
 * city takes 70 KB of cells and instances in flash, and a decompression cache
 * for the 9 active chunks plus the neighbour rows the renderer and the
 * collisions read would cost 10+ KB of RAM, the scarcer resource)
 * and at most 1023 chunks per side (so metres fit in e_fx). */
void e_world_init(e_world *w, const e_game_data *data);

/* ---- Cells --------------------------------------------------------------- */

/* The cell at cell coordinates (cx, cz); the border cell outside the map. */
const e_cell *e_world_cell_at(const e_world *w, int cx, int cz);

/* The cell that contains the world point (x, z), in metres. */
const e_cell *e_world_cell_at_pos(const e_world *w, e_fx x, e_fx z);

/* Top of a cell, in metres. */
static E_INLINE e_fx e_cell_top(const e_cell *c)
{
    return (e_fx)c->height * E_HEIGHT_STEP;
}

/* Height of the walkable surface at (x, z), in metres: the cell top, or the
 * stair surface described above for E_CELL_STAIR cells. */
e_fx e_world_height_at(const e_world *w, e_fx x, e_fx z);

/* ---- Active chunks ------------------------------------------------------- */

/* Makes the active set the E_ACTIVE_CHUNKS_SIDE^2 square of chunks centred on
 * the chunk that contains (x, z), clipped to the map (4 chunks at a map corner,
 * 6 on an edge, 9 inside, with a side of 3). A point outside the map uses the
 * nearest chunk of the map as the centre. Cheap when the centre chunk did not
 * change. */
void e_world_update_active(e_world *w, e_fx x, e_fx z);

static E_INLINE uint32_t e_world_active_count(const e_world *w)
{
    return w->active_count;
}

/* The i-th active chunk (i < e_world_active_count), row-major in Z then X;
 * stores its chunk coordinates in *cx, *cz when they are not NULL. */
const e_chunk *e_world_active_chunk(const e_world *w, uint32_t i, int *cx, int *cz);

/* ---- Movement ------------------------------------------------------------ */

/*
 * Moves a body by (dx, dz) metres horizontally and applies gravity for dt
 * seconds. Rules, in order:
 *   - The move is split into n equal sub-steps of at most 1 m (half a cell) on
 *     each axis, so a wall is never skipped.
 *   - Each sub-step moves along X, then along Z. The footprint covers
 *     [x - half_w, x + half_w) x [z - half_w, z + half_w). A covered cell
 *     blocks when its top within the footprint (the stair surface for stairs)
 *     is above y + E_STEP_MAX. When the destination has blocking cells the body
 *     stops flush against the first one and keeps its motion on the other axis
 *     (sliding). Otherwise, if the highest covered floor is above y, the body
 *     steps up onto it (vy is cleared if negative and on_ground is set).
 *   - Then gravity: vy -= E_GRAVITY * dt, y += vy * dt. If y went below the
 *     highest floor under the footprint, the body lands there (vy = 0,
 *     on_ground = 1). A body that was on the ground and is not moving up
 *     instead sticks to a floor up to E_STEP_MAX below it (walking down stairs
 *     without bouncing). Otherwise it is in the air (on_ground = 0).
 * A body that starts inside a blocking cell can still move away from it.
 * Fixed point only; no division per sub-step.
 */
void e_world_move_box(const e_world *w, e_body *b, e_fx dx, e_fx dz, e_fx dt);

/* Highest floor under the footprint of half-width half_w centred on (x, z):
 * the value e_world_move_box lands on. */
e_fx e_world_floor_under(const e_world *w, e_fx x, e_fx z, e_fx half_w);

/* ---- Raycast ------------------------------------------------------------- */

/*
 * Casts the segment from -> to through the grid (a DDA over the cells it
 * crosses, in X/Z). A cell is hit when the segment, inside that cell, goes
 * strictly below the cell top, for every kind of cell (walls and raised floors
 * alike; stairs at their stored height; the border outside the map).
 * Returns 1 and stores in *hit_t (when not NULL) the fraction t in [0, 1] of
 * the first point that is below a cell top, truncated (never past the true
 * point); returns 0 and stores E_FX_ONE when nothing is hit.
 * The traversal compares crossing points with 64-bit cross products, so it is
 * exact (no accumulated error) and does no division per step; one division
 * computes hit_t at the end.
 */
int e_world_raycast(const e_world *w, e_vec3 from, e_vec3 to, e_fx *hit_t);

#endif /* E_WORLD_H */
