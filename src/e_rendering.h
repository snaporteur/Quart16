/*
 * e_rendering.h - the frame pipeline (task T7): culling, transform, near
 * clipping, binning, then the band loop and present.
 *
 * Internal to the engine: e_engine.c owns one e_renderer and calls it from
 * e_render. The game reaches it only through e_engine.h (e_draw_prefab).
 *
 * ---------------------------------------------------------------------------
 * One frame (e_renderer_frame)
 * ---------------------------------------------------------------------------
 * 1. Cull (E_STAGE_CULL). The active chunk set follows the camera
 *    (e_world_update_active). A chunk is kept when its bounding box touches
 *    the frustum (whose far plane is E_DRAW_DISTANCE) and, while the camera
 *    is inside the map and not above E_PVS_EYE_MAX, when the PVS mask of the
 *    camera's eye region has it (e_assets.h; r->use_pvs turns this off, and
 *    r->pvs_culled counts the chunks it skipped). Its instances, and the
 *    dynamic objects of e_draw_prefab, are kept when their bounding sphere
 *    does; each gets a level of detail from its LOD depth (e_assets.h: the
 *    nearest depth of its bounding box, at least 9/11 of the camera's
 *    Chebyshev distance to its chunk): the full mesh, the box mesh, an
 *    impostor (a box with the extents of the full mesh in the prefab's
 *    impostor material) or nothing. At most E_MAX_INSTANCES_VISIBLE are kept.
 *    The same depth gives the instance its single fog level, so an instance
 *    is in full fog before it is dropped or its chunk leaves the window.
 *
 * 2. Transform (E_STAGE_TRANSFORM). Everything is turned into screen
 *    triangles in the per-frame arena:
 *    - Grid surfaces, generated from the cells of the kept chunks:
 *        tops: each row of a chunk is cut into runs of identical cells
 *          (height, ground, NO_FLOOR), one polygon per run, skipped for
 *          E_CELL_NO_FLOOR and when the camera is not above it. A sloped
 *          cell (E_CELL_SLOPED) is a run of its own, drawn as its two
 *          triangles, textured (R_TEX, one repeat per cell) and back-face
 *          culled, with the light of its e_slope and one fog level each. The long edges
 *          of a run also get a vertex at every run boundary of the
 *          neighbouring row, so that no vertex of a neighbour lies inside an
 *          edge (no T-junction, hence no crack between rows);
 *        sides: a vertical quad where two neighbouring cells differ in
 *          height, facing the lower cell, in the higher cell's ground
 *          material, flat; skipped when the higher cell is NO_FLOOR (its
 *          instance mesh has its own walls) and when the camera is behind it.
 *          Next to a sloped cell the side follows both edges (one cell per
 *          piece, two triangles when the edges cross, in the higher cell's
 *          material). Nothing is drawn against the outside of the map. North and south
 *          sides are cut into 2-cell pieces (the top above them gets the
 *          matching vertices), so that each piece gets its own fog level.
 *    - Meshes: vertices are rotated camera-relative (view = Rview * (Ryaw p +
 *      T - C), composed once per instance), projected lazily (only the ones a
 *      kept triangle uses), shared between the faces of the mesh.
 *    - Every triangle is clipped against the near plane Z = E_NEAR in view
 *      space (e_clip_near) and backface-culled on the screen (both windings
 *      are kept for E_FACE_DOUBLE_SIDED faces and for the grid, whose
 *      visibility is decided analytically).
 *    - Light: e_face.light for yaw 0, recomputed from the rotated normal and
 *      sun_dir otherwise (ambient + (255 - ambient) * max(0, n.sun), the
 *      compiler's formula); E_MAT_UNLIT is full light. Fog: from the depth Z,
 *      fog start -> level 0 to fog end -> E_FOG_LEVELS - 1 (game data, the
 *      scene's fog; defaults E_FOG_START and E_DRAW_DISTANCE), rounded
 *      (E_MAT_NO_FOG: level 0). Mesh faces get the level of their
 *      instance's LOD depth; grid sides the mean depth of their corners, at
 *      least 9/11 of the camera's Chebyshev distance to the side (a bound of
 *      the depth of its on-screen points). Horizontal faces get it per screen
 *      row: a horizontal
 *      plane has a constant depth along a row, so the rows where its fog level
 *      changes are computed once per plane and the triangle is drawn once per
 *      fog slice into a sub-band limited to those rows (pixel-exact, since the
 *      rasterizer gives the same result whatever the band split).
 *    - Horizontal faces (grid tops, E_FACE_HORIZONTAL faces) use the floor
 *      rasterizer when their material is textured (exact perspective, texture
 *      laid in world X/Z, one texture repeat per cell for a texture of any
 *      size), and flat triangles otherwise. One e_floor setup per distinct
 *      (plane height, texture width) per frame, cached (E_RENDER_MAX_PLANES).
 *    - Guard band (task T10): a triangle that reaches beyond E_RASTER_GUARD
 *      px is clipped once here (e_raster_clip_guard) and kept as the pieces
 *      of its fan, with the new vertices appended to the vertex buffer, so
 *      the bands never clip.
 *    - Binning: each triangle records the bands its rows cover.
 *    Limits: E_MAX_VERTS screen vertices, E_MAX_TRIS triangles and
 *    E_MAX_BIN_ENTRIES bin entries per frame. Past a limit, triangles are
 *    dropped and counted in e_stats.tris_dropped; nothing overflows.
 *
 * 3. Bands (E_STAGE_RASTER, E_STAGE_PRESENT): for each band, top to bottom,
 *    ask the target callback for the band's colour memory when there is one
 *    (e_render_to; else the renderer's own band buffer), e_band_clear to the
 *    sky colour, draw its bin, call present. A triangle is set up
 *    (e_raster_prep*: sorted edges and planes) once, at the first band that
 *    draws it, and all its fog slices in that band share the setup; when it
 *    spans more bands the setup is kept in a slot of the frame arena until
 *    its last band, so each later band only clips the prepared edges to its
 *    rows, and the slot is then recycled (task T10). With the arena full the
 *    setup is simply redone per band: same pixels, never a drop.
 *
 * Memory: the band colour and depth buffers are persistent (allocated by
 * e_renderer_init); everything else lives in the frame arena, which the
 * caller resets before each frame:
 *   screen vertices  E_MAX_VERTS * 20 B        = 40 KB
 *   triangles        E_MAX_TRIS * 12 B         = 12 KB
 *   bins             2 B per bin entry (<= E_MAX_BIN_ENTRIES), as used
 *   kept instances   E_MAX_INSTANCES_VISIBLE * 24 B = 3 KB
 *   plane cache      E_RENDER_MAX_PLANES * ~80 B    = 4 KB
 *   mesh scratch     16 B per vertex of the mesh being transformed
 *   setup cache      one pointer per kept triangle, plus 64 B (128 B when
 *                    textured) per triangle crossing a band boundary at the
 *                    same time (slots are recycled), as used
 */
#ifndef E_RENDERING_H
#define E_RENDERING_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"
#include "e_math.h"
#include "e_memory.h"
#include "e_raster.h"
#include "e_camera.h"
#include "e_world.h"
#include "e_engine.h"

/* Distinct horizontal planes (height, texture width) per frame. A horizontal
 * face beyond that is drawn with one fog level for the whole triangle (and
 * flat when textured). RAM: ~80 B each, per frame. */
#define E_RENDER_MAX_PLANES 48

/* One e_draw_prefab submission. */
/* e_dynamic.kind */
enum { E_DYN_PREFAB = 0, E_DYN_PART = 1, E_DYN_SPRITE = 2 };

/* One object to draw this frame. 40 bytes on 32-bit targets: what it is
 * decides which member of `u` holds it. */
typedef struct e_dynamic {
    e_vec3   pos;
    uint8_t  kind;     /* E_DYN_* */
    uint8_t  mirror;   /* E_DYN_SPRITE: flipped */
    uint16_t index;    /* E_DYN_PREFAB: the prefab; E_DYN_SPRITE: atlas cell */
    union {
        struct {
            e_angle yaw, pitch, roll;   /* e_draw_prefab(_rot) */
        } o;
        struct {
            const e_mesh *mesh;         /* a character's part */
            int16_t m[9];               /* its rotation, row-major, 2.14 */
        } part;
        const e_impostor *sprite;       /* a character's impostor */
    } u;
} e_dynamic;

/* How the bands draw their triangles (e_renderer.raster_path). Every path
 * gives the same pixels; tests compare them. */
enum {
    E_RASTER_PATH_CACHED = 0,   /* default: guard-band clipping at bin time,
                                   one setup per triangle per frame */
    E_RASTER_PATH_NOCACHE = 1,  /* clipping at bin time, setup redone in
                                   every band (what a full arena falls back
                                   to) */
    E_RASTER_PATH_LEGACY = 2    /* the pre-T10 path: e_raster_tri_* in every
                                   band, which clips and sets up each time */
};

typedef struct e_renderer {
    const e_game_data *data;
    uint8_t   use_pvs;              /* 1 (default): skip the chunks the PVS
                                       hides; 0 draws every active chunk in
                                       the frustum (tests, debugging) */
    uint8_t   raster_path;          /* E_RASTER_PATH_*, 0 (cached) by
                                       default; tests and benchmarks only */
    uint8_t   pad0[2];
    uint32_t  pvs_culled;           /* chunks of the last frame skipped by the
                                       PVS (they were in the frustum) */
    e_color  *band_color;           /* E_SCREEN_W * E_BAND_H, persistent */
    uint16_t *band_depth;           /* E_SCREEN_W * E_BAND_H, persistent */
    e_fx      fog_z[E_FOG_LEVELS];  /* fog_z[k]: depth where level k starts
                                       (k >= 1); fog_z[0] = 0 */
    uint8_t   light_top;            /* light of a face facing +Y */
    uint8_t   light_side[4];        /* facing +X, -X, +Z, -Z */
    uint8_t   pad[3];
    uint32_t  ndynamic;
    uint32_t  dynamic_dropped;      /* submissions beyond E_MAX_DYNAMIC */
    e_dynamic dynamic[E_MAX_DYNAMIC];
} e_renderer;

/* Allocates the band buffers from `persistent` and precomputes the lighting
 * and fog constants of the game. Returns 0 when the arena is full. */
int e_renderer_init(e_renderer *r, const e_game_data *data, e_arena *persistent);

/* Points the renderer at another scene of the same game (e_set_scene): the
 * fog range and the light levels of `data`, and no pending dynamic object.
 * Allocates nothing. */
void e_renderer_set_data(e_renderer *r, const e_game_data *data);

/* Queues a prefab for the next frame. Returns 0 (and counts it) when the
 * queue is full or the prefab index is invalid. */
int e_renderer_submit(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw);

/* A bare mesh at pos turned by rot (a character's part, e_draw_character):
 * always its full mesh, fogged at its depth. Returns 0 past E_MAX_DYNAMIC. */
int e_renderer_submit_mesh(e_renderer *r, const e_mesh *mesh, e_vec3 pos, const e_mat3 *rot);

/* An impostor sprite at pos (the character's origin): cell `cell` of its
 * atlas, mirrored when `mirror`, as an upright quad facing the camera. */
int e_renderer_submit_sprite(e_renderer *r, const e_impostor *sprite, uint16_t cell, int mirror,
                             e_vec3 pos);

/* Same with a full orientation (e_draw_prefab_rot). */
int e_renderer_submit_rot(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                          e_angle roll);

/* Renders one frame (see above), then clears the dynamic queue. `frame` is
 * the per-frame arena, already reset by the caller. target may be NULL (the
 * bands are drawn into the renderer's band buffer); otherwise it gives the
 * colour memory of each band (e_target_fn, e_engine.h). Fills the render fields of
 * *stats (stage_us[CULL..PRESENT], tris_*, verts_transformed,
 * instances_drawn, chunks_drawn, verts_drawn, bin_entries); the caller
 * fills the others. */
void e_renderer_frame(e_renderer *r, const e_camera *cam, e_world *w, e_arena *frame,
                      e_target_fn target, e_present_fn present, void *user, e_stats *stats);

/* ---- Near-plane clipping (exposed for the tests) ------------------------- */

/* A view-space vertex with its texture coordinates (16.16 texels). */
typedef struct e_clipv {
    e_vec3  p;
    int32_t u, v;
} e_clipv;

/*
 * Clips the triangle in[0..2] against Z >= E_NEAR (Sutherland-Hodgman).
 * Writes 0, 3 or 4 vertices to out, in the winding order of the input, and
 * returns their count. New vertices lie exactly on Z = E_NEAR; they are
 * computed from the inside end of the edge, so two triangles that share an
 * edge get the same point. 64-bit divisions: a cold path.
 */
int e_clip_near(const e_clipv in[3], e_clipv out[4]);

#endif /* E_RENDERING_H */
