/*
 * e_rendering.h - the frame pipeline: culling, transform, near clipping,
 * binning, then the band loop and present.
 *
 * Internal to the engine: e_engine.c owns one e_renderer and calls it from
 * e_render. The game reaches it only through e_engine.h (e_draw_prefab*).
 *
 * Modules (in this directory)
 *   e_rendering.c          the renderer object, the queue of dynamic objects,
 *                          one frame as a sequence of stages
 *   e_render_internal.h    the data of one frame, shared by the stages
 *   e_render_cull.c        stage 1: visible chunks and instances, levels of detail
 *   e_render_transform.c   stage 2, one translation unit written in parts:
 *     e_render_emit.h        one triangle: near clipping, projection, rejection,
 *                            guard band, limits; the horizontal planes
 *     e_render_grid.h        the surfaces of the cell grid
 *     e_render_mesh.h        meshes, boxes, characters, sprites
 *   e_render_clip.c        the near-plane clipper (e_clip_near)
 *   e_render_bands.c       binning, the setup cache and stage 3, the band loop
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
 *    dynamic objects of e_draw_prefab*, are kept when their bounding sphere
 *    (half as large again for an animated or a sprite prefab) touches the
 *    frustum. Each gets a level of detail from its LOD depth (e_assets.h: the
 *    nearest depth of its bounding box, at least 9/11 of the camera's
 *    Chebyshev distance to its chunk): the full mesh (an animated character:
 *    its posed parts), the box mesh, the impostor (the prefab's sprite when it
 *    has one and stands upright, else a box with the extents of the full mesh
 *    in the prefab's impostor material) or nothing. At most
 *    E_MAX_INSTANCES_VISIBLE are kept.
 *    The same depth gives the instance its single fog level, so an instance
 *    is in full fog before it is dropped or its chunk leaves the window.
 *
 * 2. Transform (E_STAGE_TRANSFORM). Everything is turned into screen
 *    triangles in the per-frame arena:
 *    - Grid surfaces, generated from the cells of the kept chunks:
 *        tops: each row of a chunk is cut into runs of identical cells
 *          (height, ground, NO_FLOOR), one polygon per run, skipped for
 *          E_CELL_NO_FLOOR and when the camera is not above it. The long edges
 *          of a run also get a vertex at every run boundary of the
 *          neighbouring row, so that no vertex of a neighbour lies inside an
 *          edge (no T-junction, hence no crack between rows);
 *        sloped tops: a sloped cell (E_CELL_SLOPED) is a run of its own, drawn
 *          as its two triangles, textured (one repeat per cell) and back-face
 *          culled, each with the light of its e_slope and its own fog level;
 *        sides: a vertical quad where two neighbouring cells differ in
 *          height, facing the lower cell, in the higher cell's ground
 *          material, flat; skipped when the higher cell is NO_FLOOR (its
 *          instance mesh has its own walls) and when the camera is behind it.
 *          Next to a sloped cell the side follows both edges (one cell per
 *          piece, two triangles when the edges cross, in the higher cell's
 *          material). Nothing is drawn against the outside of the map. North
 *          and south sides are cut into 2-cell pieces (the top above them gets
 *          the matching vertices), so that each piece gets its own fog level.
 *    - Meshes: vertices are rotated camera-relative (view = Rview * (Rmodel p +
 *      T - C), composed once per instance). The vertices of textured faces are
 *      projected per face; the others lazily (only the ones a kept triangle
 *      uses) and shared between the faces of the mesh.
 *    - Characters: the parts are posed down the skeleton (e_anim.h) and each
 *      drawn as a mesh with the character's fog level.
 *    - Sprites: an upright textured quad facing the camera.
 *    - Every triangle is clipped against the near plane Z = E_NEAR in view
 *      space (e_clip_near). Mesh faces and sloped tops are backface-culled on
 *      the screen; both windings are kept for E_FACE_DOUBLE_SIDED faces, for
 *      sprites and for the flat tops and sides of the grid, whose visibility
 *      is decided analytically.
 *    - Light: e_face.light for yaw 0 (unless e_game_data.relight), recomputed from the rotated normal and
 *      sun_dir otherwise (ambient + (255 - ambient) * max(0, n.sun), the
 *      compiler's formula); E_MAT_UNLIT is full light.
 *    - Fog: from the depth Z, fog start -> level 0 to fog end ->
 *      E_FOG_LEVELS - 1 (game data, the scene's fog; defaults E_FOG_START and
 *      E_DRAW_DISTANCE), rounded (E_MAT_NO_FOG: level 0). Mesh faces get the
 *      level of their instance's LOD depth; grid sides the mean depth of their
 *      corners, at least 9/11 of the camera's Chebyshev distance to the side
 *      (a bound of the depth of its on-screen points). Horizontal faces get it
 *      per screen row: a horizontal plane has a constant depth along a row, so
 *      the rows where its fog level changes are computed once per plane and
 *      the triangle is drawn once per fog slice into a sub-band limited to
 *      those rows (pixel-exact, since the rasterizer gives the same result
 *      whatever the band split).
 *    - Horizontal faces (grid tops, E_FACE_HORIZONTAL faces) use the floor
 *      rasterizer when their material is textured (exact perspective, texture
 *      laid in world X/Z, one texture repeat per cell for a texture of any
 *      size), and flat triangles otherwise. One e_floor setup per distinct
 *      (plane height, texture width) per frame, cached (E_RENDER_MAX_PLANES).
 *    - Guard band: a triangle that reaches beyond E_RASTER_GUARD pixels is
 *      clipped once here (e_raster_clip_guard) and kept as the pieces of its
 *      fan, with the new vertices appended to the vertex buffer, so the bands
 *      never clip.
 *    - Binning: each triangle records the bands its rows cover, and the
 *      triangles are then sorted by band.
 *    Limits: E_MAX_VERTS screen vertices, E_MAX_TRIS triangles and
 *    E_MAX_BIN_ENTRIES bin entries per frame. Past a limit, triangles are
 *    dropped and counted in e_stats.tris_dropped; nothing overflows.
 *
 * 3. Bands (E_STAGE_RASTER, E_STAGE_PRESENT): for each band, top to bottom,
 *    ask the target callback for the band's colour memory when there is one
 *    (e_render_to; else the renderer's own band buffer), clear it to the sky
 *    colour (in platform memory: clear the depth only, then write the sky
 *    where nothing was drawn), draw its triangles, call present. A triangle
 *    is set up (e_raster_prep*: sorted edges and planes) once, at the first
 *    band that draws it, and all its fog slices in that band share the setup;
 *    when it spans more bands the setup is kept in a slot of the frame arena
 *    until its last band, so each later band only clips the prepared edges to
 *    its rows, and the slot is then recycled. With the arena full the setup is
 *    simply redone per band: same pixels, never a drop.
 *    The 2D layer (e_text.h: e_draw_text, e_draw_rect) is drawn into each
 *    band last, over the 3D and the sky, just before present.
 *
 * Memory: the band colour and depth buffers are persistent (allocated by
 * e_renderer_init); everything else lives in the frame arena, which the
 * caller resets before each frame:
 *   screen vertices  E_MAX_VERTS * 20 B        = 40 KB
 *   triangles        E_MAX_TRIS * 12 B         = 12 KB
 *   bins             2 B per bin entry (<= E_MAX_BIN_ENTRIES), as used
 *   kept instances   E_MAX_INSTANCES_VISIBLE * 36 B = 4.6 KB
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
#include "e_text.h"

/* Distinct horizontal planes (height, texture width) per frame. A horizontal
 * face beyond that is drawn with one fog level for the whole triangle (and
 * flat when textured). RAM: ~80 B each, per frame. */
#define E_RENDER_MAX_PLANES 48

/* One object to draw this frame (an e_draw_prefab* call). 28 bytes. */
typedef struct e_dynamic {
    e_vec3   pos;
    e_fx     time;     /* seconds into `anim` */
    uint16_t prefab;
    e_angle  yaw;
    e_angle  pitch;    /* tilt: 0 for upright objects */
    e_angle  roll;
    int16_t  anim;     /* animation of the prefab's character, -1: rest pose */
} e_dynamic;

/* How the bands draw their triangles (e_renderer.raster_path). Every path
 * gives the same pixels; tests compare them. */
enum {
    E_RASTER_PATH_CACHED = 0,   /* default: guard-band clipping at bin time,
                                   one setup per triangle per frame */
    E_RASTER_PATH_NOCACHE = 1,  /* clipping at bin time, setup redone in
                                   every band (what a full arena falls back
                                   to) */
    E_RASTER_PATH_IMMEDIATE = 2 /* the reference path: e_raster_tri_* in every
                                   band, which clips and sets up each time */
};

typedef struct e_renderer {
    const e_game_data *data;
    uint8_t   use_pvs;              /* 1 (default): skip the chunks the PVS
                                       hides; 0 draws every active chunk in
                                       the frustum (tests, debugging) */
    uint8_t   raster_path;          /* E_RASTER_PATH_*, 0 (cached) by
                                       default; tests and benchmarks only */
    uint8_t   far_view;             /* the world's far_view fog_z was made for */
    uint8_t   pad0;
    uint32_t  pvs_culled;           /* chunks of the last frame skipped by the
                                       PVS (they were in the frustum) */
    e_color  *band_color;           /* E_SCREEN_W * E_BAND_H, persistent */
    uint16_t *band_depth;           /* E_SCREEN_W * E_BAND_H, persistent */
    e_fx      fog_z[E_FOG_LEVELS];  /* fog_z[k]: depth where level k starts
                                       (k >= 1); fog_z[0] = 0 */
    uint8_t   light_top;            /* light of a face facing +Y */
    uint8_t   light_side[4];        /* facing +X, -X, +Z, -Z */
    uint8_t   no_world;             /* 1: the next frame is one colour under the
                                       2D layer (e_draw_no_world) */
    e_color   no_world_color;
    uint32_t  ndynamic;
    uint32_t  dynamic_dropped;      /* submissions beyond E_MAX_DYNAMIC */
    e_dynamic dynamic[E_MAX_DYNAMIC];
    e_overlay overlay;              /* the 2D layer of the next frame */
} e_renderer;

/* Allocates the band buffers from `persistent` and precomputes the lighting
 * and fog constants of the game. Returns 0 when the arena is full. */
int e_renderer_init(e_renderer *r, const e_game_data *data, e_arena *persistent);

/* Points the renderer at another scene of the same game (e_set_scene): the
 * fog range and the light levels of `data`, and no pending dynamic object or
 * 2D element.
 * Allocates nothing. */
void e_renderer_set_data(e_renderer *r, const e_game_data *data);

/* Queues a prefab for the next frame. Returns 0 (and counts it) when the
 * queue is full or the prefab index is invalid. */
int e_renderer_submit(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw);

/* Same in a pose of the prefab's character (e_draw_prefab_anim). */
int e_renderer_submit_anim(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, int anim,
                           e_fx time);

/* Same with a full orientation (e_draw_prefab_rot). */
int e_renderer_submit_rot(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                          e_angle roll);

/* Renders one frame (see above), then clears the dynamic queue and the 2D
 * layer. `frame` is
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
