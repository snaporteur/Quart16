/*
 * e_config.h - per-target configuration: screen, bands, heap, limits, world.
 *
 * Every size limit of the engine is a constant here, and the budgets that can
 * be checked at compile time are checked with E_STATIC_ASSERT at the end of this
 * file.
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
 * Size of the single static engine heap (e_memory.h): persistent
 * arena + per-frame arena + pools. Its main users (docs/memory.md):
 *   band colour + depth          47 360 B  persistent
 *   screen vertices               40 KB    per frame (E_MAX_VERTS * 20 B)
 *   triangle list                 12 KB    per frame (E_MAX_TRIS * 12 B)
 *   band bins                      2 B     per frame and bin entry used
 *   kept instances               4.6 KB    per frame (E_MAX_INSTANCES_VISIBLE
 *                                          * 36 B)
 *   active chunks                 ~110 B   (in the engine state)
 * Measured with the demo's city on a 64-bit computer (tests/bench_city.c,
 * tests/test_city.c): 50 800 B persistent, frame arena peak 73 216 B.
 * The desktop uses the NumWorks size on purpose, so that an overflow shows up
 * on the desktop first. The 200 KB engine RAM budget (heap + static data +
 * stack) is therefore met by the NumWorks and desktop builds; the Casio has
 * more RAM and gets headroom.
 */
#if defined(E_TARGET_CASIO)
#  define E_HEAP_SIZE (200u * 1024u)       /* 204 800 B */
#else
/* NumWorks: the firmware gives external apps 149 080 B of RAM (read from a
 * calculator on Epsilon 22.2.8), for .data + .bss; the stack is the OS's.
 * 140 KB leaves ~5.5 KB for the rest of .bss and for later firmwares. */
#  define E_HEAP_SIZE (140u * 1024u)       /* 143 360 B (NumWorks, desktop) */
#endif

/* Alignment of every heap allocation unless asked otherwise, in bytes. */
#define E_HEAP_ALIGN 8

/* ------------------------------------------------------------------------- */
/* Per-frame rendering limits                                                */
/* ------------------------------------------------------------------------- */

/* Screen vertices per frame (all visible instances together, plus the ones
 * guard-band clipping adds). RAM: E_MAX_VERTS * sizeof(e_rvert) = 2048 * 20 B
 * = 40 KB of frame arena. Measured worst case on the city (tests/bench_city.c,
 * 3000 random cameras up to 25 m): 661, so 2048 keeps a x3 margin. */
#define E_MAX_VERTS 2048

/* Triangles kept per frame after culling and clipping (guard-band fan pieces
 * included). RAM: E_MAX_TRIS * 12 B = 12 KB of frame arena. Measured worst
 * case on the city (tests/bench_city.c, its drive): 210, so 1024 keeps almost
 * a x5 margin. */
#define E_MAX_TRIS 1024

/* Entries of the band bins (one per triangle per band it touches; most
 * triangles touch 1-2 bands). RAM: E_MAX_BIN_ENTRIES * 2 B (uint16 triangle
 * index) = 8 KB. */
#define E_MAX_BIN_ENTRIES 4096

/* Instances kept per frame after culling (with their LOD and transform).
 * RAM: E_MAX_INSTANCES_VISIBLE * 36 B = 4.6 KB of frame arena. */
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
 * A slope may rise by more per cell: steepness is E_CELL_STEEP. */
#define E_STEP_MAX E_FX_FRAC(1, 2)

/* Feet at most this far above the top of an E_CELL_WATER cell are in the
 * water (e_world_in_water): actors drown, vehicles sink. 1/8 m: a bridge deck
 * one height step (0.25 m) above the water is dry. */
#define E_WATER_REACH E_FX_FRAC(1, 8)

/* Gravity used by e_world_move_box, in m/s^2. */
#define E_GRAVITY E_FX_FRAC(981, 100)

/*
 * Draw distance: the far plane of the frustum, as a view depth (Z), and the
 * depth where fog reaches the sky colour (the last fog level starts half a
 * level before it), so nothing pops in or out at the far plane.
 * It is bounded by the active chunk window: a point at depth Z on screen is at
 * most E_FRUSTUM_CORNER_NUM / E_FRUSTUM_CORNER_DEN * Z from the camera (the
 * frustum corner, sqrt(1 + tan^2(30) + (111 / 277.1)^2) = 1.2222 for a 60 degree
 * horizontal FOV at 320x222), and every point less than
 * (E_ACTIVE_CHUNKS_SIDE / 2) * E_CHUNK_SIZE = 32 m away is in the window. So
 * 26 m is the largest depth whose geometry never enters or leaves the window
 * while it is not in full fog (checked below).
 */
#define E_DRAW_DISTANCE E_FX(26)

/* 11/9 >= 1.2222: the largest distance / depth ratio of an on-screen point.
 * Must be revised with E_FOV or the screen aspect. */
#define E_FRUSTUM_CORNER_NUM 11
#define E_FRUSTUM_CORNER_DEN 9

/* Default depth where fog starts (fog level 0 before it), for game data with
 * no fog range (fog_end == 0); compiled data takes it from the scene's fog. */
#define E_FOG_START E_FX(12)

/*
 * Active chunks: a square of E_ACTIVE_CHUNKS_SIDE^2 chunks around the camera
 * (3 x 3 = 9), re-centred when the camera enters another chunk. Nothing else
 * of the world is held in RAM, so the engine RAM does not depend on the map
 * size. RAM: ~12 B per entry (pointers, coordinates) = ~110 B. Chunks are
 * never compressed (see e_world.h), so there is no decompression cache.
 */
#define E_ACTIVE_CHUNKS_SIDE 3

/*
 * The far view (e_set_far_view): the fog and the draw distance are doubled and
 * the active window is E_FAR_CHUNKS_SIDE^2 chunks. E_FAR_VIEW (CMake option of
 * the same name): 0 not compiled, 1 compiled and off at start, 2 compiled and
 * on at start. Its cost when compiled: the larger window in the engine state
 * (128 B), the PVS masks of the larger window in flash (132 B per chunk).
 * E_FAR_DISTANCE obeys the rule of E_DRAW_DISTANCE: 64 m * 9/11 = 52.4 m at
 * most.
 */
#ifndef E_FAR_VIEW
#  define E_FAR_VIEW 1
#endif
#define E_FAR_SCALE       2     /* what the far view multiplies distances by */
#define E_FAR_DISTANCE    (E_DRAW_DISTANCE * E_FAR_SCALE)   /* 52 m */
#define E_FAR_CHUNKS_SIDE 5

#if E_FAR_VIEW
#  define E_MAX_ACTIVE_CHUNKS (E_FAR_CHUNKS_SIDE * E_FAR_CHUNKS_SIDE)
#else
#  define E_MAX_ACTIVE_CHUNKS (E_ACTIVE_CHUNKS_SIDE * E_ACTIVE_CHUNKS_SIDE)
#endif

/*
 * Potentially visible sets (e_assets.h, workflow/compiler/src/pvs.rs). A chunk is cut
 * into E_PVS_REGIONS_SIDE^2 eye regions of E_PVS_REGION_CELLS^2 cells (8 m),
 * and each region has one mask of the active window per eye level: level 0
 * is valid for cameras up to E_PVS_EYE_LOW (world Y), level 1 up to
 * E_PVS_EYE_MAX. Above that (a free debug camera) the renderer ignores the
 * PVS. The follow camera of the demo game is ~2.8 m above the feet, up to ~6 m when
 * a wall pushes it up, and the highest floor of the sample city is 2.25 m.
 * Flash: E_PVS_MASKS * 2 B = 64 B per chunk. The compiler uses the same
 * values (workflow/compiler/src/ir.rs).
 */
#define E_PVS_EYE_LOW       E_FX(5)
#define E_PVS_EYE_MAX       E_FX(10)
#define E_PVS_LEVELS        2
#define E_PVS_REGION_CELLS  4
#define E_PVS_REGIONS_SIDE  (E_CHUNK_CELLS / E_PVS_REGION_CELLS)
#define E_PVS_MASKS         (E_PVS_LEVELS * E_PVS_REGIONS_SIDE * E_PVS_REGIONS_SIDE)

/* Dynamic objects (e_draw_prefab*) per frame: every actor and vehicle a game
 * puts in its pools (e_actor.h, e_vehicle.h) plus whatever else it draws. A
 * game checks its own budget with E_STATIC_ASSERT (the demo game: 12 actors, 8
 * vehicles, 4 impact markers and 4 weapons in hand). RAM: sizeof(e_dynamic) =
 * 28 B each in the renderer, in the persistent arena of the engine heap:
 * 784 B. */
#define E_MAX_DYNAMIC 28

/* ------------------------------------------------------------------------- */
/* Gameplay modules (src/engine/play)                                        */
/* ------------------------------------------------------------------------- */

/*
 * The pools are allocated from the persistent arena of the engine heap with the
 * capacities the game asks for, only for the modules it starts: nothing here
 * costs RAM by itself. RAM per entry on the 32-bit targets: an actor 76 B, a
 * vehicle 56 B, one byte per actor and per vehicle for the spawner.
 */
#define E_MAX_ACTORS         127  /* capacity of the actor pool: indices are int8_t */
#define E_MAX_VEHICLES       127  /* capacity of the vehicle pool, likewise */
#define E_MAX_ACTOR_TYPES    255  /* entries of a game's actor type table */
#define E_MAX_VEHICLE_TYPES  255  /* entries of a game's vehicle type table */

/* Vehicle physics (e_vehicle.h). A step longer than E_VEHICLE_DT_MAX seconds is
 * cut to it, and the motion of one step is split into up to
 * E_VEHICLE_MAX_SUBSTEPS parts of at most E_VEHICLE_SUBSTEP metres, so that no
 * wall is skipped: together they bound the speed of a vehicle type
 * (e_vehicles_init refuses faster ones). */
#define E_VEHICLE_DT_MAX       E_FX_FRAC(1, 10)
#define E_VEHICLE_SUBSTEP      E_FX_FRAC(1, 2)
#define E_VEHICLE_MAX_SUBSTEPS 8            /* a power of two */
/* Halvings of a move blocked by a wall: flush to 1/8 of the sub-step. */
#define E_VEHICLE_BISECT       3
/* Half-width of the small probes at the four corners of a vehicle. */
#define E_VEHICLE_CORNER_HALF  E_FX_FRAC(1, 16)

/* AI (e_ai.h). A side branch worth taking is walkable ground that runs at least
 * this many cells (a 2-cell wide pavement's other row is not a branch). */
#define E_AI_BRANCH_RUN        3
/* Decisions without progress before a stuck driver looks for its lane again. */
#define E_AI_STUCK_THINKS      40
/* Decisions a driver waits for its turn at a junction before it goes anyway, and
 * behind something parked before it drives round it. */
#define E_AI_TURN_THINKS       40
#define E_AI_PASS_THINKS       6
/* Decisions it is stuck before it reverses, and for which it reverses. */
#define E_AI_BACK_THINKS       10
#define E_AI_BACK_FOR          5
/* Decisions of a panic. */
#define E_AI_PANIC_THINKS      20

/* Elevations the follow camera can try (e_follow_cam_config). */
#define E_FOLLOW_CAM_MAX_ELEVATIONS 8

/* The 2D layer of one frame (e_draw_text, e_draw_rect; e_text.h): how many
 * elements (a rectangle, or one line of text) and how many characters. A full
 * screen line is 53 characters of the 6 px font. RAM: 12 B per element and
 * 1 B per character, in the renderer (persistent arena): 1 280 B. */
#define E_MAX_OVERLAY_ITEMS 64
#define E_MAX_OVERLAY_CHARS 512

/* The user interface (e_ui.h), allocated only when the data has panels. The
 * compiler checks the first three (workflow/formats/src/ui.rs). */
#define E_UI_MAX_PANELS  32
#define E_UI_MAX_WIDGETS 64   /* of one panel */
#define E_UI_MAX_VALUES  32   /* 4 B each */
#define E_UI_MAX_MENUS   4    /* shown over one another */

/* Cutscenes (e_cutscene.h). The actors of one cutscene share the
 * E_MAX_DYNAMIC objects of the frame with what the game draws; 8 B of RAM
 * each in the engine state. The subtitle box spans the screen but for a
 * margin; the compiler wraps the texts to it (workflow/compiler/src/cutscene.rs:
 * margin and padding on both sides, and the room of the waiting mark). */
#define E_CUTSCENE_MAX_ACTORS 12
#define E_SUBTITLE_MARGIN     4
#define E_SUBTITLE_PAD        4
#define E_SUBTITLE_BG         E_RGB(0, 0, 0)
#define E_SUBTITLE_FG         E_RGB(255, 255, 255)
#define E_SUBTITLE_SPEAKER_FG E_RGB(255, 208, 64)

/* Most parts of a limbed character (the renderer poses them on the stack:
 * 48 B each). */
#define E_CHARACTER_MAX_PARTS 16

/* The logic module (e_logic.h), allocated by e_logic_init. The compiler checks
 * the data against the limits on entities, values, `once` outputs, variables,
 * flags and results (workflow/compiler/src/logic.rs). */
#define E_MAX_ENTS        512   /* entities of the whole game, player included */
#define E_MAX_ENT_VALUES  128   /* entities with a value (timers, counters...) */
#define E_MAX_ONCE        1024  /* messages sent only once */
#define E_MAX_GS_VARS     64    /* variables of every gamestate */
#define E_MAX_GS_FLAGS    64    /* flags shared by the gamestates */
#define E_MAX_GS_RESULTS  256   /* results of every gamestate */
#define E_MAX_GROUPS      64    /* loadgroups */
#define E_MAX_GS_STACKS   4     /* gamestates running side by side */
#define E_MAX_GS_DEPTH    4     /* gamestates run by one another */
#define E_LOGIC_QUEUE     48    /* messages waiting */
#define E_LOGIC_PER_FRAME 64    /* messages delivered in a frame: the rest waits,
                                   so a loop of relays cannot freeze the game */
#define E_LOGIC_TOUCHED   8     /* zones the player can be inside at once */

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
E_STATIC_ASSERT(E_ACTIVE_CHUNKS_SIDE % 2 == 1, active_window_is_centred);
E_STATIC_ASSERT(E_ACTIVE_CHUNKS_SIDE * E_ACTIVE_CHUNKS_SIDE <= 16, pvs_masks_hold_the_window);
E_STATIC_ASSERT(E_FAR_CHUNKS_SIDE * E_FAR_CHUNKS_SIDE < 32, far_pvs_masks_hold_the_window);
E_STATIC_ASSERT(E_FAR_CHUNKS_SIDE % 2 == 1, far_window_is_centred);
E_STATIC_ASSERT(E_FAR_VIEW >= 0 && E_FAR_VIEW <= 2, far_view_is_0_1_or_2);
E_STATIC_ASSERT(E_CHUNK_CELLS % E_PVS_REGION_CELLS == 0, pvs_regions_tile_a_chunk);
E_STATIC_ASSERT(E_PVS_EYE_LOW < E_PVS_EYE_MAX, pvs_levels_increase);
E_STATIC_ASSERT((int64_t)E_DRAW_DISTANCE * E_FRUSTUM_CORNER_NUM <=
                    (int64_t)(E_ACTIVE_CHUNKS_SIDE / 2) * E_CHUNK_SIZE * E_FRUSTUM_CORNER_DEN,
                active_chunks_cover_the_draw_distance);
E_STATIC_ASSERT((int64_t)E_FAR_DISTANCE * E_FRUSTUM_CORNER_NUM <=
                    (int64_t)(E_FAR_CHUNKS_SIDE / 2) * E_CHUNK_SIZE * E_FRUSTUM_CORNER_DEN,
                far_chunks_cover_the_far_distance);
E_STATIC_ASSERT(E_FOG_START < E_DRAW_DISTANCE, fog_starts_before_the_far_plane);
E_STATIC_ASSERT(E_NEAR > 0 && E_NEAR < E_DRAW_DISTANCE, near_plane_is_valid);
E_STATIC_ASSERT(E_STEP_MAX % E_HEIGHT_STEP == 0, step_max_is_whole_height_units);
E_STATIC_ASSERT(2u * 2u * E_SCREEN_W * E_BAND_H < E_HEAP_SIZE / 2u,
                band_buffers_leave_room_in_the_heap);

#endif /* E_CONFIG_H */
