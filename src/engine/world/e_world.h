/*
 * e_world.h - the cell grid: cell access, ground height, active chunks, box
 * movement with collisions, and the camera raycast. Its modules are listed in
 * e_world_internal.h.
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
 * raycast also use the blocking volumes of the placed objects (E_VOL_BLOCKS,
 * e_assets.h), never their meshes; see "Volumes" below.
 *
 * Top of a cell: height * E_HEIGHT_STEP metres, whatever its flags (a SOLID cell
 * is a wall of that height, any other cell a floor at that height; WATER and
 * NO_FLOOR change nothing here).
 *
 * Outside the map, e_world_cell_at returns a border cell: SOLID, height 255
 * (63.75 m), so the map edges are walls for the raycast. e_world_move_box
 * treats the border as blocking at any height.
 *
 * Sloped cells (E_CELL_SLOPED, e_assets.h): the surface is the two triangles of
 * the cell's corners (e_slope_eval); the floor under a footprint is the highest
 * point of that surface inside it. A steep cell (E_CELL_STEEP: a triangle
 * rises more than 45 degrees) is a wall for movement: it blocks a body when
 * its surface inside the footprint is above the feet at all, so a body can
 * walk down or across it but not up. The raycast does not use the surface: for
 * the ray a sloped cell is a column of its highest corner.
 *
 * Volumes: each chunk lists the volumes over its cells. A body
 * collides with a blocking volume over the part of the volume's base its
 * footprint covers (lowest bottom, highest top there):
 *   - a volume whose bottom is at or above the head (y + height) is overhead:
 *     the body walks under it (a bridge deck, a tunnel roof);
 *   - one whose top is above y + E_STEP_MAX is a wall: the body stops flush
 *     against the base's extent in the footprint's band, and slides;
 *   - otherwise its top is a floor (a bridge deck one walks onto, a step).
 * Falling lands on the highest floor up to y + E_STEP_MAX, so a body under a
 * bridge stays on the ground. A rising body stops below the bottom of a volume
 * over its head (a ceiling). A body with height 0 never walks under anything.
 * The ray hits the blocking volumes too (their prism, Cyrus-Beck), and zones
 * (E_VOL_ZONE) are only found by e_world_zones_at.
 */
#ifndef E_WORLD_H
#define E_WORLD_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"
#include "e_math.h"

/* log2 of the number of cells along a chunk side (E_CHUNK_CELLS). */
#define E_CHUNK_CELLS_SHIFT 4
/* log2 of the cell and chunk sizes in e_fx units (2 m = 1 << 17). */
#define E_CELL_SHIFT  17
#define E_CHUNK_SHIFT (E_CELL_SHIFT + E_CHUNK_CELLS_SHIFT)

/* Height of the border cell returned outside the map, in E_HEIGHT_STEP units. */
#define E_WORLD_BORDER_HEIGHT 255u

/* One entry of the active chunk set. */
typedef struct e_world_active {
    const e_chunk *chunk;
    int16_t        cx, cz;   /* chunk coordinates */
} e_world_active;

/* An instance drawn away from its place (a door that is not shut). 16 bytes. */
typedef struct e_ent_move {
    e_vec3   d;         /* metres, world axes */
    e_angle  yaw;       /* added to its yaw */
    uint16_t entity;    /* 1 + its entity */
} e_ent_move;

typedef struct e_world {
    const e_game_data *data;
    int32_t chunks_w, chunks_h;   /* map size in chunks */
    int32_t cells_w, cells_h;     /* map size in cells */
    e_fx    size_x, size_z;       /* map size in metres */

    /* Active chunk set: the chunks of [x0, x1) x [z0, z1), row-major. */
    int32_t active_x0, active_z0, active_x1, active_z1;
    /* State of the entities (E_ENTS_* bits, e_logic.h), NULL: all are there.
     * It hides instances and volumes; e_set_scene keeps it. */
    const uint8_t *ents;
    /* The instances of entities that are drawn elsewhere, for the renderer only: the
     * volumes never move (e_play_classes.h, func_door). NULL: none. */
    const e_ent_move *moves;
    uint32_t nmoves;

    uint8_t far_view;             /* 1: the far view is on (e_set_far_view, which
                                     alone changes it); e_set_scene keeps it */
    uint8_t pad[3];
    uint32_t active_count;
    e_world_active active[E_MAX_ACTIVE_CHUNKS];
} e_world;

/* A moving box: square footprint of side 2 * half_w centred on (x, z), feet at
 * y, `height` metres tall. vy is the vertical speed in m/s (positive up). */
typedef struct e_body {
    e_fx x, y, z;
    e_fx vy;
    e_fx half_w;    /* > 0 */
    e_fx height;    /* > 0: walking under volumes and ceilings (volumes only) */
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

/* 1 when feet at (x, y, z), in metres, stand in water: the cell of (x, z) is
 * E_CELL_WATER and y is at most E_WATER_REACH above its top, so a bridge deck
 * over the water stays dry. Actors on foot drown there and vehicles sink
 * (e_actor.h, e_vehicle.h). */
int e_world_in_water(const e_world *w, e_fx x, e_fx y, e_fx z);

/* The chunk that holds cell (cx, cz), which must be inside the map. */
static E_INLINE const e_chunk *e_world_chunk_of_cell(const e_world *w, int cx, int cz)
{
    return &w->data->chunks[(cz >> E_CHUNK_CELLS_SHIFT) * w->chunks_w +
                            (cx >> E_CHUNK_CELLS_SHIFT)];
}

/* Top of a cell, in metres. */
static E_INLINE e_fx e_cell_top(const e_cell *c)
{
    return (e_fx)c->height * E_HEIGHT_STEP;
}

/* Highest surface at (x, z), in metres: the cell top (the slope surface for
 * E_CELL_SLOPED cells), or the top of a blocking volume over the point, at any
 * height (e_world_floor_at is the floor for feet at a given height). */
e_fx e_world_height_at(const e_world *w, e_fx x, e_fx z);

/* The corners of cell (cx, cz) when it is sloped, else NULL. */
const e_slope *e_world_slope_at(const e_world *w, int cx, int cz);

/* Surface height of a slope at (u, v) metres from the cell's north-west
 * corner, u east and v south, both in [0, E_CELL_SIZE] (e_assets.h). */
e_fx e_slope_eval(const e_slope *s, e_fx u, e_fx v);

/* ---- Volumes, zones, instances and props ----------------------------------- */

/* Bits of e_world.ents[]: the rest is the logic module's (e_logic.h). */
#define E_ENTS_ABSENT    0x01u /* its loadgroup is not loaded */
#define E_ENTS_KILLED    0x02u
#define E_ENTS_HIDDEN    0x04u /* not drawn */
#define E_ENTS_NOT_SOLID 0x08u /* its blocking volumes do not block */

/* Non-zero when one of `bits` is set for the instance or volume of `entity`
 * (e_instance.entity): scenery never has any. */
static E_INLINE unsigned e_world_ent_has(const e_world *w, uint16_t entity, unsigned bits)
{
    return entity != 0 && w->ents != NULL ? w->ents[entity - 1] & bits : 0u;
}

/* Where an entity's instance is drawn, NULL: at its place. */
static E_INLINE const e_ent_move *e_world_move_of(const e_world *w, uint16_t entity)
{
    uint32_t k;
    for (k = 0; entity != 0 && k < w->nmoves; k++) {
        if (w->moves[k].entity == entity) return &w->moves[k];
    }
    return NULL;
}

/* 1 when a box (a square of side 2 * half_w, feet at y) is in a blocking volume of
 * entity `ent`, whether it blocks for now or not. Reads every volume of the scene. */
int e_world_ent_holds(const e_world *w, int ent, e_fx x, e_fx z, e_fx half_w, e_fx y,
                      e_fx height);

/* Height of plane p of volume v at (x, z), in metres. */
e_fx e_vplane_eval(const e_volume *v, const e_vplane *p, e_fx x, e_fx z);

/* One zone containing a point. */
typedef struct e_world_zone {
    const e_volume *volume;
    uint8_t  tag;        /* DATA_TAG_<TAG> */
    uint16_t instance;   /* index into e_game_data.instances: its props and position */
} e_world_zone;

/* The zones containing p (inside the base, between the bottom and the top):
 * stores up to `max` in out and returns how many there are (it may be more
 * than max). */
int e_world_zones_at(const e_world *w, e_vec3 p, e_world_zone *out, int max);

/* Instance i of e_game_data.instances; stores its world position in *pos when
 * pos is not NULL (a search over the chunks: not for every frame). */
const e_instance *e_world_instance(const e_world *w, uint16_t i, e_vec3 *pos);

/* Integer property `key` (DATA_PROP_<KEY>) of instance i: 1 and *value when it
 * has it, else 0 (value untouched). */
int e_world_prop(const e_world *w, uint16_t instance, uint8_t key, int32_t *value);

/* ---- Active chunks ------------------------------------------------------- */

/* Side of the active window, in chunks. Constant without E_FAR_VIEW. */
static E_INLINE int e_world_window_side(const e_world *w)
{
    return E_FAR_VIEW && w->far_view ? E_FAR_CHUNKS_SIDE : E_ACTIVE_CHUNKS_SIDE;
}

/* The draw distance: E_DRAW_DISTANCE, or E_FAR_DISTANCE in the far view. */
static E_INLINE e_fx e_world_draw_distance(const e_world *w)
{
    return E_FAR_VIEW && w->far_view ? E_FAR_DISTANCE : E_DRAW_DISTANCE;
}

/* Makes the active set the e_world_window_side()^2 square of chunks centred on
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
 *     blocks when its top within the footprint (the slope surface for sloped
 *     cells) is above y + E_STEP_MAX, or above y for a steep cell. When the destination has blocking cells the body
 *     stops flush against the first one and keeps its motion on the other axis
 *     (sliding). Otherwise, if the highest covered floor is above y, the body
 *     steps up onto it (vy is cleared if negative and on_ground is set).
 *   - Then gravity: vy -= E_GRAVITY * dt, y += vy * dt. If y went below the
 *     highest floor under the footprint, the body lands there (vy = 0,
 *     on_ground = 1). A body that was on the ground and is not moving up
 *     instead sticks to a floor up to E_STEP_MAX below it (walking down stairs
 *     or slopes without bouncing). Otherwise it is in the air (on_ground = 0).
 * A body that starts inside a blocking cell can still move away from it.
 * Fixed point only; no division per sub-step.
 */
void e_world_move_box(const e_world *w, e_body *b, e_fx dx, e_fx dz, e_fx dt);

/* Highest floor under the footprint of half-width half_w centred on (x, z):
 * the cell tops and the tops of the blocking volumes, at any height (a car's
 * probe compares it with its own height). */
e_fx e_world_floor_under(const e_world *w, e_fx x, e_fx z, e_fx half_w);

/* The floor a body with its feet at y lands on: like e_world_floor_under, but
 * a volume counts only when its top is at most y + E_STEP_MAX (so the deck of
 * a bridge is not the floor of the road under it). */
e_fx e_world_floor_at(const e_world *w, e_fx x, e_fx z, e_fx half_w, e_fx y);

/* ---- Raycast ------------------------------------------------------------- */

/*
 * Casts the segment from -> to through the grid (a DDA over the cells it
 * crosses, in X/Z). A cell is hit when the segment, inside that cell, goes
 * strictly below the cell top (and a blocking volume when the segment enters
 * its prism), for every kind of cell (walls and raised floors
 * alike; sloped cells at their highest corner; the border outside the map).
 * Returns 1 and stores in *hit_t (when not NULL) the fraction t in [0, 1] of
 * the first point that is below a cell top, truncated (never past the true
 * point); returns 0 and stores E_FX_ONE when nothing is hit.
 * The traversal compares crossing points with 64-bit cross products, so it is
 * exact (no accumulated error) and does no division per step; one division
 * computes hit_t at the end.
 */
int e_world_raycast(const e_world *w, e_vec3 from, e_vec3 to, e_fx *hit_t);

#endif /* E_WORLD_H */
