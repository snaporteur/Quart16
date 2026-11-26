/*
 * e_config.h - per-target configuration: screen, bands, heap, limits, world.
 *
 * Contract header (task T0; T10 tunes the values). Every size limit of the
 * engine is a constant here, and the budgets that can be checked at compile
 * time are checked with E_STATIC_ASSERT at the end of this file.
 *
 * The target is chosen by defining exactly one of E_TARGET_DESKTOP,
 * E_TARGET_NUMWORKS or E_TARGET_CASIO on the compiler command line
 * (-DE_TARGET_CASIO). Nothing defined means desktop.
 *
 * RAM figures in the comments are bytes of engine heap (or static RAM) that a
 * value costs. Flash is not counted: game content is read in place.
 */
#ifndef E_CONFIG_H
#define E_CONFIG_H

#include "e_types.h"

/* ------------------------------------------------------------------------- */
/* Target                                                                    */
/* ------------------------------------------------------------------------- */

#if !defined(E_TARGET_DESKTOP) && !defined(E_TARGET_NUMWORKS) && !defined(E_TARGET_CASIO)
#  define E_TARGET_DESKTOP 1
#endif

#if (defined(E_TARGET_DESKTOP) + defined(E_TARGET_NUMWORKS) + defined(E_TARGET_CASIO)) != 1
#  error "Define exactly one of E_TARGET_DESKTOP, E_TARGET_NUMWORKS, E_TARGET_CASIO"
#endif

#if defined(E_TARGET_DESKTOP)
#  define E_TARGET_NAME "desktop"
#elif defined(E_TARGET_NUMWORKS)
#  define E_TARGET_NAME "numworks"
#else
#  define E_TARGET_NAME "casio"
#endif

/* ------------------------------------------------------------------------- */
/* Screen and bands                                                          */
/* ------------------------------------------------------------------------- */

/* Render resolution, identical on every target (the NumWorks panel is
 * 320x240: the front-end centres or letterboxes the 222 rows). */
#define E_SCREEN_W 320
#define E_SCREEN_H 222

/*
 * The frame is rendered in horizontal bands of E_BAND_H rows; each band is
 * sent to the platform with the present callback, so there is never a full
 * framebuffer in engine RAM.
 *   band colour buffer: E_SCREEN_W * E_BAND_H * 2 B = 23 680 B
 *   band depth buffer:  E_SCREEN_W * E_BAND_H * 2 B = 23 680 B (16-bit 1/z)
 * E_BAND_H must divide E_SCREEN_H (222 = 6 * 37), so there is no partial band.
 * Smaller bands save RAM but re-walk the triangles that span several bands.
 */
#define E_BAND_H     37
#define E_BAND_COUNT (E_SCREEN_H / E_BAND_H)   /* 6 bands per frame */

/* ------------------------------------------------------------------------- */
/* Engine heap                                                               */
/* ------------------------------------------------------------------------- */

/*
 * Size of the single static engine heap (e_memory.h, task T2): persistent
 * arena + per-frame arena + pools. Estimated use (plan.md section 3.3):
 *   band colour + depth          47 360 B  persistent
 *   transformed vertices         16-32 KB  per frame (E_MAX_VERTS * 8-16 B)
 *   triangle list + band bins    ~24 KB    per frame
 *   active chunks                 4-12 KB  pool
 *   visible instances             ~2 KB    per frame
 *   engine + game state           ~4 KB    persistent
 *   total                       ~100-125 KB
 * The desktop uses the NumWorks size on purpose, so that an overflow shows up
 * on the desktop first. The 200 KB engine RAM budget (heap + static data +
 * stack) is therefore met by the NumWorks and desktop builds; the Casio has
 * more RAM and gets headroom.
 */
#if defined(E_TARGET_CASIO)
#  define E_HEAP_SIZE (200u * 1024u)       /* 204 800 B */
#else
#  define E_HEAP_SIZE (150u * 1024u)       /* 153 600 B (NumWorks, desktop) */
#endif

/* Alignment of every heap allocation unless asked otherwise, in bytes. */
#define E_HEAP_ALIGN 8

/* ------------------------------------------------------------------------- */
/* Per-frame rendering limits                                                */
/* ------------------------------------------------------------------------- */

/* Vertices transformed per frame (all visible instances together).
 * RAM: E_MAX_VERTS * sizeof(transformed vertex) = 2048 * 8 B = 16 KB
 * (32 KB if the pipeline also keeps view-space positions for clipping). */
#define E_MAX_VERTS 2048

/* Triangles kept per frame after culling and clipping.
 * RAM: E_MAX_TRIS * ~8 B = 16 KB. */
#define E_MAX_TRIS 2048

/* Entries of the band bins (one per triangle per band it touches; most
 * triangles touch 1-2 bands). RAM: E_MAX_BIN_ENTRIES * 2 B (uint16 triangle
 * index) = 8 KB. */
#define E_MAX_BIN_ENTRIES 4096

/* Instances kept per frame after culling (with their LOD and transform).
 * RAM: E_MAX_INSTANCES_VISIBLE * ~16 B = 2 KB. */
#define E_MAX_INSTANCES_VISIBLE 128

/* Largest mesh the compiler may emit. A mesh is transformed in one go, so it
 * must fit in the per-frame vertex buffer. No RAM of its own. */
#define E_MESH_MAX_VERTS 1024
#define E_MESH_MAX_FACES 1024

/* Largest texture side, log2 (7 -> 128 texels). Flash only. */
#define E_TEXTURE_MAX_LOG2 7

/* ------------------------------------------------------------------------- */
/* World                                                                     */
/* ------------------------------------------------------------------------- */

/* Side of a grid cell: 2 m. */
#define E_CELL_SIZE E_FX(2)

/* Unit of e_cell.height: 0.25 m, so a uint8_t height covers 0-63.75 m. */
#define E_HEIGHT_STEP E_FX_FRAC(1, 4)

/* A chunk is E_CHUNK_CELLS x E_CHUNK_CELLS cells (16 x 16 = 32 m x 32 m).
 * Flash: 256 cells * 4 B = 1 KB per chunk, plus its instances. */
#define E_CHUNK_CELLS 16
#define E_CHUNK_SIZE  (E_CELL_SIZE * E_CHUNK_CELLS)   /* 32 m */

/* Highest step the player climbs without jumping: 0.5 m (2 height units).
 * Grid stairs rise by at most this much per cell. */
#define E_STEP_MAX E_FX_FRAC(1, 2)

/* Gravity used by e_world_move_box, in m/s^2. */
#define E_GRAVITY E_FX_FRAC(981, 100)

/* Draw distance (far plane), 32 m = one chunk. Fog reaches the sky colour
 * here, which hides the far plane. */
#define E_DRAW_DISTANCE E_FX(32)

/* Distance where fog starts. */
#define E_FOG_START E_FX(16)

/*
 * Active chunks: a square of E_ACTIVE_CHUNKS_SIDE^2 chunks around the camera
 * (3 x 3 = 9). A disc of radius E_DRAW_DISTANCE spans at most
 * 2 * E_DRAW_DISTANCE / E_CHUNK_SIZE + 1 chunks per axis (checked below).
 * RAM: ~16 B per entry (pointers, coordinates) = ~150 B; ~1.1 KB per entry
 * more once chunks are compressed and need a decompressed copy (T9).
 */
#define E_ACTIVE_CHUNKS_SIDE 3
#define E_MAX_ACTIVE_CHUNKS  (E_ACTIVE_CHUNKS_SIDE * E_ACTIVE_CHUNKS_SIDE)

/* Near plane: 0.25 m. A bigger value gives more 1/z depth precision and less
 * clipping; the third-person camera never gets closer to a wall than this. */
#define E_NEAR E_FX_FRAC(1, 4)

/* Horizontal field of view: 60 degrees (an e_angle). */
#define E_FOV E_ANGLE_DEG(60)

/* ------------------------------------------------------------------------- */
/* Compile-time checks                                                       */
/* ------------------------------------------------------------------------- */

E_STATIC_ASSERT(E_SCREEN_H % E_BAND_H == 0, band_height_divides_screen_height);
E_STATIC_ASSERT(E_MAX_VERTS <= 65535, vertex_indices_fit_in_uint16);
E_STATIC_ASSERT(E_MAX_TRIS <= 65535, triangle_indices_fit_in_uint16);
E_STATIC_ASSERT(E_MESH_MAX_VERTS <= E_MAX_VERTS, a_mesh_fits_in_the_vertex_buffer);
E_STATIC_ASSERT(2 * E_DRAW_DISTANCE <= (E_ACTIVE_CHUNKS_SIDE - 1) * E_CHUNK_SIZE,
                active_chunks_cover_the_draw_distance);
E_STATIC_ASSERT(E_FOG_START < E_DRAW_DISTANCE, fog_starts_before_the_far_plane);
E_STATIC_ASSERT(E_NEAR > 0 && E_NEAR < E_DRAW_DISTANCE, near_plane_is_valid);
E_STATIC_ASSERT(E_STEP_MAX % E_HEIGHT_STEP == 0, step_max_is_whole_height_units);
E_STATIC_ASSERT(2u * 2u * E_SCREEN_W * E_BAND_H < E_HEAP_SIZE / 2u,
                band_buffers_leave_room_in_the_heap);

#endif /* E_CONFIG_H */
