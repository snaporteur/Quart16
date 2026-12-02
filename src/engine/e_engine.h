/*
 * e_engine.h - public API of tinyengine.
 *
 * This is the only header that the front-ends (main*.c) need; a game also
 * includes the headers of the gameplay modules it uses, whose entry point is
 * e_play.h (actors, vehicles, AI, cameras).
 *
 * The platform owns the main loop, the input and the timing. Each frame it:
 *     e_update(e, &input, dt);          // runs the game logic (g_update)
 *     e_render(e, present, user);       // calls present() once per band
 * The engine never touches the hardware: it receives input and time, and
 * hands pixels back one band of E_BAND_H rows at a time. A platform whose
 * screen memory the CPU can write (the Casio VRAM) can instead have each
 * band drawn straight there with e_render_to, and skip the copy.
 *
 *     static void present(void *user, int y, int h, const e_color *pixels)
 *     {
 *         // copy E_SCREEN_W * h RGB565 pixels to rows [y, y + h) of the screen
 *     }
 *
 *     e_engine *e = e_init(&g_game_data);
 *     if (!e) { ... }                   // bad data version or out of memory
 *     for (;;) {
 *         e_input in = read_keys();
 *         e_update(e, &in, dt);
 *         e_render(e, present, NULL);
 *     }
 */
#ifndef E_ENGINE_H
#define E_ENGINE_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"
#include "e_math.h"
#include "e_camera.h"
#include "e_world.h"

/* ------------------------------------------------------------------------- */
/* Input                                                                     */
/* ------------------------------------------------------------------------- */

/* Buttons, as bits of e_input.held / e_input.pressed. Each front-end maps its
 * keys onto these (see main.c for the desktop mapping). */
#define E_BTN_UP     (1u << 0)
#define E_BTN_DOWN   (1u << 1)
#define E_BTN_LEFT   (1u << 2)
#define E_BTN_RIGHT  (1u << 3)
#define E_BTN_A      (1u << 4)
#define E_BTN_B      (1u << 5)
#define E_BTN_X      (1u << 6)
#define E_BTN_Y      (1u << 7)
#define E_BTN_L      (1u << 8)
#define E_BTN_R      (1u << 9)
#define E_BTN_START  (1u << 10)
#define E_BTN_SELECT (1u << 11)
#define E_BTN_COUNT  12

/* The buttons e_cutscene_step reads; define them before including this header
 * (or in e_config.h) to change them. */
#ifndef E_CUTSCENE_BTN_NEXT
#  define E_CUTSCENE_BTN_NEXT E_BTN_A       /* past a waiting subtitle */
#  define E_CUTSCENE_BTN_SKIP E_BTN_SELECT  /* end the whole cutscene */
#endif

/* State of the buttons for one update. */
typedef struct e_input {
    uint32_t held;     /* E_BTN_* bits of the buttons down now */
    uint32_t pressed;  /* E_BTN_* bits that went down since the previous
                          update (held & ~previous held) */
} e_input;

/* ------------------------------------------------------------------------- */
/* Output                                                                    */
/* ------------------------------------------------------------------------- */

/*
 * Receives one finished band of the frame: rows [y, y + h) of the screen, as
 * E_SCREEN_W * h RGB565 pixels, row-major, top row first. h is E_BAND_H for
 * every band (E_BAND_H divides E_SCREEN_H). The pixels are only valid during
 * the call: copy them out. `user` is the pointer passed to e_render.
 */
typedef void (*e_present_fn)(void *user, int y, int h, const e_color *pixels);

/*
 * Optional: gives the engine the memory to draw the colour of the
 * band at rows [y, y + h) into, e.g. the matching part of the platform's
 * VRAM. Called once per band, top to bottom, just before the band is drawn.
 * Return a pointer to the band's top-left pixel and set *stride to the
 * distance between its rows in pixels (>= E_SCREEN_W), or return NULL to
 * have this band drawn into the engine's own buffer as e_render does.
 * The engine writes every pixel of the E_SCREEN_W x h area (it starts by
 * clearing it to the sky colour), may read back what it wrote, and touches
 * nothing outside it. The memory must stay valid until present returns for
 * that band. The engine still owns the depth buffer.
 * present is still called once the band is finished, with pixels pointing at
 * that memory: its rows are then `stride` pixels apart, not E_SCREEN_W, and
 * a present that receives the target pointer has nothing left to copy.
 */
typedef e_color *(*e_target_fn)(void *user, int y, int h, int *stride);

/* ------------------------------------------------------------------------- */
/* Statistics                                                                */
/* ------------------------------------------------------------------------- */

/* Measured stages of a frame, indices of e_stats.stage_us. */
enum {
    E_STAGE_UPDATE = 0,    /* e_update: game logic, collisions */
    E_STAGE_CULL = 1,      /* chunk and instance culling, LOD choice */
    E_STAGE_TRANSFORM = 2, /* vertex transform, face culling, clipping, binning */
    E_STAGE_RASTER = 3,    /* drawing the bands (excluding present) */
    E_STAGE_PRESENT = 4,   /* time spent inside the present callback */
    E_STAGE_COUNT = 5
};

/*
 * Engine statistics, refreshed by every e_update / e_render. Times come from
 * the e_platform_time_us() hook; they are 0 on a platform that keeps the
 * default hook. Cycles on a device = microseconds * CPU MHz.
 */
typedef struct e_stats {
    uint32_t frame;                     /* frames rendered since e_init */
    uint32_t frame_us;                  /* last e_update + e_render, us */
    uint32_t stage_us[E_STAGE_COUNT];   /* last frame, per stage, us */

    uint32_t tris_submitted;            /* triangles of the visible meshes */
    uint32_t tris_drawn;                /* triangles left after culling and
                                           clipping, sent to the rasterizer */
    uint32_t verts_transformed;
    uint32_t instances_drawn;

    uint32_t heap_capacity;             /* E_HEAP_SIZE */
    uint32_t heap_persistent_used;      /* bytes of the persistent arena */
    uint32_t heap_persistent_peak;      /* high-water mark */
    uint32_t heap_frame_used;           /* per-frame arena, last frame */
    uint32_t heap_frame_peak;           /* high-water mark over all frames */

    uint32_t tris_dropped;              /* triangles lost to a per-frame limit
                                           (E_MAX_VERTS, E_MAX_TRIS,
                                           E_MAX_BIN_ENTRIES, instances);
                                           0 in a healthy frame */
    uint32_t chunks_drawn;              /* active chunks inside the frustum */
    uint32_t verts_drawn;               /* screen vertices of the last frame
                                           (<= E_MAX_VERTS) */
    uint32_t bin_entries;               /* triangle x band entries of the last
                                           frame (<= E_MAX_BIN_ENTRIES) */
} e_stats;

/* ------------------------------------------------------------------------- */
/* Engine                                                                    */
/* ------------------------------------------------------------------------- */

/* The engine state. Opaque: it is defined in e_engine.c and allocated from the
 * engine heap. */
typedef struct e_engine e_engine;

/*
 * Starts the engine on a game (normally &g_game_data from data.h) and calls
 * the game's g_init. Returns NULL if data is NULL, has another
 * E_ASSETS_VERSION, or does not fit in the engine heap. Call it once.
 */
e_engine *e_init(const e_game_data *data);

/*
 * Switches to another scene of the same game (an entry of data->scenes, see
 * e_assets.h): the world and the renderer read `scene` from now on, the
 * active chunks move to its default spawn, and pending dynamic objects are
 * dropped. Nothing is allocated or loaded. The game moves its actors and the
 * camera itself (e_play_reset, e_follow_cam_set_scene). Returns 0 and changes nothing
 * when scene is NULL, has another version, or does not share this game's
 * textures, materials, meshes and prefabs.
 */
int e_set_scene(e_engine *e, const e_game_data *scene);

/*
 * Turns the far view (e_config.h, E_FAR_VIEW) on or off, at any time, menus and
 * cutscenes included: no allocation, effective from the next e_render. Scene
 * changes keep it; e_init resets it. Returns 0 and does nothing when it is not
 * compiled.
 */
int e_set_far_view(e_engine *e, int on);

/* 1 when the far view is on, 0 when it is off, -1 when it is not compiled. */
int e_far_view(const e_engine *e);

/* Advances the game by dt seconds (e_fx, e.g. E_FX_FRAC(1, 24)); calls
 * g_update. `in` must not be NULL. */
void e_update(e_engine *e, const e_input *in, e_fx dt);

/* Renders one frame, calling present once per band, top to bottom. */
void e_render(e_engine *e, e_present_fn present, void *user);

/* The same, drawing each band into the memory that target gives (see
 * e_target_fn), then calling present for it. target NULL is e_render. Both
 * callbacks get `user`. The pixels are identical to e_render's. */
void e_render_to(e_engine *e, e_target_fn target, e_present_fn present, void *user);

/* Statistics of the last frame. The pointer stays valid until the end. */
const e_stats *e_get_stats(const e_engine *e);

/* ------------------------------------------------------------------------- */
/* Camera, world and drawing                                                 */
/* ------------------------------------------------------------------------- */

/*
 * The camera e_render draws from (e_camera.h: position, yaw, pitch, no roll).
 * The game moves it, typically in g_update: with the cameras of
 * e_game_camera.h, or e_camera_look_at and e_camera_follow. After e_init it is 6 m behind the spawn point (along
 * spawn_yaw) and 3 m above it, looking at 1 m above the spawn point.
 */
e_camera *e_engine_camera(e_engine *e);

/* The world of the game (e_world.h): cell queries, e_world_move_box,
 * e_world_raycast. The engine updates its active chunks around the camera in
 * e_render. */
e_world *e_engine_world(e_engine *e);

/*
 * Draws prefab (an index into e_game_data.prefabs) at pos (world metres, the
 * mesh pivot) turned by yaw, in the next e_render only: call it every frame,
 * e.g. from g_update. At most E_MAX_DYNAMIC per frame (e_rendering.h); extra
 * calls and invalid prefabs are ignored.
 *
 * Like a placed instance, the object takes the level of detail of its view
 * depth (e_assets.h): the full mesh, the far mesh, then its sprite impostor
 * (or a box), then nothing. A limbed character is in its rest pose.
 */
void e_draw_prefab(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw);

/*
 * Same, in the pose of animation `anim` of the prefab's character (an index
 * into its anims, -1 for the rest pose) at `time` seconds from the
 * animation's start. At the full level the parts are posed down the skeleton;
 * further away the far mesh, or the sprite of that animation. A prefab
 * without a character (or an invalid `anim`) is drawn as by e_draw_prefab.
 */
void e_draw_prefab_anim(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw, int anim,
                        e_fx time);

/*
 * Same as e_draw_prefab with a full orientation: R = Ry(yaw) * Rx(pitch) *
 * Rz(roll), every angle right-handed about its axis (pitch > 0 raises the -Z
 * front, roll > 0 raises the +X side). A tilted object relights its faces,
 * draws its horizontal faces as ordinary triangles and, having no upright
 * sprite, is a box at the impostor level. pitch = roll = 0 is e_draw_prefab.
 */
void e_draw_prefab_rot(e_engine *e, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                       e_angle roll);

/* ------------------------------------------------------------------------- */
/* Text (the 2D layer, drawn over the 3D image)                              */
/* ------------------------------------------------------------------------- */

/*
 * Draws the UTF-8 string `text` in the game's font with its top left corner at
 * screen pixel (x, y), in the next e_render only: call it every frame. '\n'
 * starts a new line (font->h + 1 pixels lower), a character the font lacks
 * shows as '?', and what is off the screen is clipped. The string is copied.
 * At most E_MAX_OVERLAY_ITEMS lines and rectangles and E_MAX_OVERLAY_CHARS
 * characters per frame (e_config.h); what does not fit is dropped. Does
 * nothing when the game data has no font.
 */
void e_draw_text(e_engine *e, int x, int y, const char *text, e_color color);

/*
 * Draws a filled rectangle of w x h pixels at (x, y), clipped to the screen, in
 * the next e_render only. Rectangles and texts are drawn in call order: a box
 * behind a text is drawn first.
 */
void e_draw_rect(e_engine *e, int x, int y, int w, int h, e_color color);

/* Same, halving the brightness of what is already there. */
void e_draw_dim(e_engine *e, int x, int y, int w, int h);

/* Draws image `image` of the panels (e_assets.h, e_ui_data.images) with its top
 * left corner at (x, y), in the next e_render only; nothing for an invalid one. */
void e_draw_image(e_engine *e, int x, int y, int image);

/* The next e_render fills the screen with `color` instead of drawing the world
 * and the objects; the 2D layer is drawn over it. */
void e_draw_no_world(e_engine *e, e_color color);

/* Width in pixels of the widest line of `text` in the game's font (0 without a
 * font), e.g. to right-align or centre it. */
int e_text_width(const e_game_data *d, const char *text);

/* The text `id` of the game data (DATA_TEXT_*, or a "text:" instance prop), or
 * "" for an invalid index. The pointer stays valid until the end. */
const char *e_text(const e_game_data *d, int id);

/* Index of the animation called `name` of character prefab `prefab`, or -1
 * (no such animation, or not a character). */
int e_character_anim(const e_game_data *d, uint16_t prefab, const char *name);

/* ------------------------------------------------------------------------- */
/* Cutscenes                                                                 */
/* ------------------------------------------------------------------------- */

/*
 * The engine plays one cutscene at a time (e_assets.h, docs/formats.md section
 * 6). It owns the clock, the camera, the actors and the subtitles; the game
 * decides what happens around it. A game does, from g_update:
 *
 *     e_cutscene_play(e, DATA_CUTSCENE_INTRO);      once, to start it
 *     ...
 *     if (e_cutscene_step(e, in, dt)) {             every frame while it runs
 *         draw what stays visible (e_play_draw leaves out the player when the
 *         cutscene has a `player` actor), and move nothing;
 *     }
 *     while ((ev = e_cutscene_event(e)) >= 0) react to DATA_EVENT_*;
 *     once it has ended: put the player at e_cutscene_player's pose and take
 *     the camera back.
 *
 * The demo game does all of this in its cutscene module.
 */

/*
 * Starts cutscene `id` (DATA_CUTSCENE_*) at its beginning and places the camera
 * on it. Returns 0, changing nothing, when the id is invalid, the cutscene
 * belongs to another scene than the current one, one is already running, or
 * events of the last one have not all been taken (e_cutscene_event).
 */
int e_cutscene_play(e_engine *e, int id);

/* Same with a cutscene given directly, e.g. one written in C. It must stay
 * valid while it plays, set its `scene`, and have a duration > 0 and at most
 * E_CUTSCENE_MAX_ACTORS actors. */
int e_cutscene_play_data(e_engine *e, const e_cutscene *cut);

/*
 * One frame of the running cutscene; call it from g_update. A new press of
 * E_CUTSCENE_BTN_SKIP ends it; a new press of E_CUTSCENE_BTN_NEXT resumes
 * after a waiting subtitle (`in` may be NULL: no button). Then the clock moves
 * on by dt (it stops at a waiting subtitle; looping animations go on), the
 * camera is placed, and the actors and the subtitle are queued for the next
 * e_render. Returns 1 while the cutscene goes on, 0 when none runs or it has
 * just ended (nothing queued then: the game draws its own frame).
 */
int e_cutscene_step(e_engine *e, const e_input *in, e_fx dt);

/* Resumes after a waiting subtitle, or ends the cutscene, without a button. */
void e_cutscene_advance(e_engine *e);
void e_cutscene_skip(e_engine *e);

/* 1 while a cutscene runs; and while it waits for the player. */
int e_cutscene_running(const e_engine *e);
int e_cutscene_waiting(const e_engine *e);

/*
 * The id (DATA_EVENT_*) of the next event that happened and has not been taken,
 * or -1. Events come in order; ending or skipping a cutscene makes all the
 * remaining ones happen. Changing scene (e_set_scene) forgets them.
 */
int e_cutscene_event(e_engine *e);

/*
 * The pose of the `player` actor of the running cutscene, or, after its end,
 * the one it ended with. pos and yaw may be NULL. Returns 0 when there is no
 * cutscene or it has no such actor.
 */
int e_cutscene_player(const e_engine *e, e_vec3 *pos, e_angle *yaw);

/* ------------------------------------------------------------------------- */
/* Hooks                                                                     */
/* ------------------------------------------------------------------------- */

/*
 * Implemented by the game, called by the engine:
 *   g_init   once, at the end of e_init, while the persistent arena of the heap
 *            is open: where the gameplay modules are started;
 *   g_update at every e_update, with the same arguments.
 * They have no default: a program that links e_engine.c must provide them
 * (unit tests can use E_TEST_GAME_STUBS from tests/e_test.h).
 */
void g_init(e_engine *e);
void g_update(e_engine *e, const e_input *in, e_fx dt);

/*
 * Implemented by the platform, optional (e_hooks.c has weak defaults):
 *   e_platform_time_us  a free-running microsecond counter, used for e_stats;
 *                       it may wrap (differences use unsigned arithmetic).
 *                       The default returns 0.
 *   e_assert_fail       see e_types.h. The default traps.
 */
uint32_t e_platform_time_us(void);

/*
 * Implemented by the platform, optional (weak defaults in e_hooks.c): where a
 * saved game is kept (e_save.h), one blob at a time.
 *   e_platform_save_write  stores `len` bytes in place of the previous blob:
 *                          1 when they are stored, 0 otherwise. The default
 *                          stores nothing (0).
 *   e_platform_save_read   copies the stored blob into buf, at most `max`
 *                          bytes: how many, or -1 when there is none. The
 *                          default has none (-1).
 */
int     e_platform_save_write(const void *bytes, uint32_t len);
int32_t e_platform_save_read(void *buf, uint32_t max);

#endif /* E_ENGINE_H */
