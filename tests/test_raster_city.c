/*
 * test_raster_city.c - the raster paths on the city of data.c: the cached
 * setup with guard-band clipping at bin time (the default), the same without
 * the cache (the full-arena fallback) and the immediate path (e_raster_tri_* in
 * every band) draw byte-identical frames, for thousands of random views and
 * with the frame arena too small for the cache; a band target with a row
 * stride gets the same pixels and nothing outside the band.
 *
 * The renderers run on the engine's world in static arenas outside the engine
 * heap (like test_city), with e_renderer.raster_path set per renderer.
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_rendering.h"

#include "city/data.c"
#include "game_unity.h"

#include <math.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)
#define NPATHS 3

static e_color g_frame[NPATHS + 1][E_SCREEN_W * E_SCREEN_H];

typedef struct target {
    e_color *frame;
    int next_y;
    int bad;
} target;

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    target *t = (target *)user;
    if (y != t->next_y || h != E_BAND_H) t->bad++;
    else memcpy(t->frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
    t->next_y = y + h;
}

static uint8_t g_mem[NPATHS][E_HEAP_SIZE];
static e_arena g_persist[NPATHS], g_frame_arena[NPATHS];
static e_renderer g_r[NPATHS];
static e_stats g_st[NPATHS];

static void renderers_init(void)
{
    int k;
    for (k = 0; k < NPATHS; k++) {
        e_arena_init(&g_persist[k], g_mem[k], E_HEAP_SIZE / 3);
        e_arena_init(&g_frame_arena[k], g_mem[k] + E_HEAP_SIZE / 3, E_HEAP_SIZE - E_HEAP_SIZE / 3);
        E_REQUIRE(e_renderer_init(&g_r[k], &g_game_data, &g_persist[k]));
        g_r[k].raster_path = (uint8_t)k;
    }
}

/* A few moving objects around the camera, the same for every renderer. */
static void submit_objects(e_renderer *r, const e_camera *cam)
{
    e_fx fx = -e_sin(cam->yaw), fz = -e_cos(cam->yaw); /* forward on the ground */
    e_fx y = cam->pos.y - E_FX(2);
    e_renderer_submit(r, DATA_PREFAB_CAR, e_v3(cam->pos.x + 3 * fx, y, cam->pos.z + 3 * fz),
                      (e_angle)(cam->yaw + 9000));
    e_renderer_submit(r, DATA_PREFAB_PEDESTRIAN,
                      e_v3(cam->pos.x + fx + fz / 2, y, cam->pos.z + fz - fx / 2), cam->yaw);
    e_renderer_submit(r, DATA_PLAYER_PREFAB, e_v3(cam->pos.x + 2 * fx, y, cam->pos.z + 2 * fz),
                      (e_angle)(cam->yaw + 32768));
}

/* Renders cam with renderer k into g_frame[k]. */
static void render_path(int k, e_engine *e, const e_camera *cam, int objects)
{
    target t;
    t.frame = g_frame[k];
    t.next_y = 0;
    t.bad = 0;
    if (objects) submit_objects(&g_r[k], cam);
    e_arena_reset(&g_frame_arena[k]);
    memset(&g_st[k], 0, sizeof(g_st[k]));
    e_renderer_frame(&g_r[k], cam, e_engine_world(e), &g_frame_arena[k], NULL, present_band, &t,
                     &g_st[k]);
    E_CHECK_EQ_INT(t.bad, 0);
}

static uint32_t g_rng = 777u;
static double rnd(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return (double)(g_rng >> 8) / 16777216.0;
}

static e_angle deg_to_angle(double d)
{
    return (e_angle)(int32_t)floor(d * 65536.0 / 360.0 + 0.5);
}

/* A random camera anywhere on the map: mostly at street level and close to
 * the ground (the views that clip the most at the guard band), some high up
 * (above E_PVS_EYE_MAX the PVS is off). */
static void random_camera(const e_world *w, e_camera *cam)
{
    double x = 2 + rnd() * 252, z = 2 + rnd() * 252, r = rnd();
    double floor_y = TO_D(e_world_floor_under(w, FX(x), FX(z), FX(0.3)));
    double y = r < 0.4 ? floor_y + 0.3 + rnd() * 0.5
                       : r < 0.8 ? floor_y + 0.8 + rnd() * 4.0 : floor_y + 0.3 + rnd() * 25.0;
    cam->pos = e_v3(FX(x), FX(y), FX(z));
    cam->yaw = deg_to_angle(rnd() * 360);
    cam->pitch = deg_to_angle(-80 + rnd() * 100);
}

static long frame_diff(const e_color *a, const e_color *b)
{
    long n = 0;
    int i;
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) n += a[i] != b[i];
    return n;
}

/* Every path draws the same pixels as the immediate one. */
E_TEST(raster_paths_are_pixel_identical)
{
    g_cutscene_set_intro(0);
    e_engine *e = e_init(&g_game_data);
    e_camera cam;
    long bad[NPATHS] = { 0, 0, 0 }, clipped_frames = 0, tris = 0;
    int n, k;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    renderers_init();
    cam = *e_engine_camera(e);
    for (n = 0; n < 3000; n++) {
        random_camera(e_engine_world(e), &cam);
        for (k = 0; k < NPATHS; k++) render_path(k, e, &cam, n % 2);
        for (k = 0; k < NPATHS - 1; k++) {
            long diff = frame_diff(g_frame[k], g_frame[E_RASTER_PATH_IMMEDIATE]);
            if (diff != 0) {
                if (bad[k] < 3)
                    fprintf(stderr, "    path %d: %ld pixels differ at (%.2f, %.2f, %.2f) yaw %u "
                            "pitch %d\n", k, diff, TO_D(cam.pos.x), TO_D(cam.pos.y),
                            TO_D(cam.pos.z), cam.yaw, (int16_t)cam.pitch);
                bad[k]++;
            }
            E_CHECK_EQ_INT(g_st[k].tris_dropped, 0);
        }
        /* Clipping at bin time adds vertices (and fan pieces) to the frame. */
        clipped_frames += g_st[E_RASTER_PATH_CACHED].verts_drawn >
                          g_st[E_RASTER_PATH_IMMEDIATE].verts_drawn;
        tris += (long)g_st[E_RASTER_PATH_CACHED].tris_drawn;
        E_CHECK_EQ_INT(g_st[E_RASTER_PATH_CACHED].verts_drawn,
                       g_st[E_RASTER_PATH_NOCACHE].verts_drawn);
    }
    printf("  %d random views: %ld clip at the guard band; %.0f tris per frame\n", n,
           clipped_frames, (double)tris / n);
    E_CHECK_EQ_INT(bad[E_RASTER_PATH_CACHED], 0);
    E_CHECK_EQ_INT(bad[E_RASTER_PATH_NOCACHE], 0);
    E_CHECK(clipped_frames > n / 20);
    e_ai_set_enabled(e, 1);
}

/* With a frame arena too small for the whole setup cache, or for any of it,
 * the frame is the same and nothing is dropped (and nothing reaches the
 * arena's overflow hook, which asserts in this debug build). */
E_TEST(a_full_arena_only_slows_the_cache_down)
{
    g_cutscene_set_intro(0);
    e_engine *e = e_init(&g_game_data);
    e_camera cam;
    int n, tested = 0;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    renderers_init();
    cam = *e_engine_camera(e);
    for (n = 0; n < 400; n++) {
        size_t need_nocache, need_cached, cap;
        int step;
        random_camera(e_engine_world(e), &cam);
        /* The arena peaks without and with the cache. */
        e_arena_init(&g_frame_arena[1], g_mem[1] + E_HEAP_SIZE / 3, E_HEAP_SIZE - E_HEAP_SIZE / 3);
        render_path(1, e, &cam, 1);
        need_nocache = e_arena_high_water(&g_frame_arena[1]);
        e_arena_init(&g_frame_arena[0], g_mem[0] + E_HEAP_SIZE / 3, E_HEAP_SIZE - E_HEAP_SIZE / 3);
        render_path(0, e, &cam, 1);
        need_cached = e_arena_high_water(&g_frame_arena[0]);
        E_CHECK(frame_diff(g_frame[0], g_frame[1]) == 0);
        if (need_cached <= need_nocache) continue; /* the cache fits under the transform peak */
        tested++;
        /* From no room at all for the cache to almost enough. */
        for (step = 0; step <= 4; step++) {
            cap = need_nocache + (need_cached - need_nocache) * (size_t)step / 5;
            e_arena_init(&g_frame_arena[0], g_mem[0] + E_HEAP_SIZE / 3, cap);
            render_path(0, e, &cam, 1);
            E_CHECK_EQ_INT(g_st[0].tris_dropped, 0);
            E_CHECK(frame_diff(g_frame[0], g_frame[1]) == 0);
        }
    }
    renderers_init();
    printf("  %d views with the arena cut between the two peaks\n", tested);
    E_CHECK(tested > 50);
    e_ai_set_enabled(e, 1);
}

/* Band target with a row stride (e_target_fn): a 396-pixel wide image, the
 * frame at (38, 1) as on the Casio. The engine writes exactly the frame's
 * pixels, the same as into its own buffer, and present gets the target. */
#define IMG_W 396
#define IMG_H 224
#define IMG_X 38
#define IMG_Y 1
#define CANARY 0xA5A5u

typedef struct img_target {
    e_color *img;
    int calls, next_y, bad;
} img_target;

static e_color g_img[IMG_W * IMG_H];

static e_color *img_band(void *user, int y, int h, int *stride)
{
    img_target *t = (img_target *)user;
    if (y != t->next_y || h != E_BAND_H) t->bad++;
    *stride = IMG_W;
    return t->img + (size_t)(IMG_Y + y) * IMG_W + IMG_X;
}

static void img_present(void *user, int y, int h, const e_color *pixels)
{
    img_target *t = (img_target *)user;
    if (pixels != t->img + (size_t)(IMG_Y + y) * IMG_W + IMG_X) t->bad++;
    t->next_y = y + h;
    t->calls++;
}

E_TEST(band_target_with_a_stride)
{
    g_cutscene_set_intro(0);
    e_engine *e = e_init(&g_game_data);
    e_camera cam;
    int n, x, y;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    renderers_init();
    cam = *e_engine_camera(e);
    for (n = 0; n < 200; n++) {
        img_target t;
        long diff = 0, outside = 0;
        random_camera(e_engine_world(e), &cam);
        render_path(0, e, &cam, 1);
        for (x = 0; x < IMG_W * IMG_H; x++) g_img[x] = CANARY;
        memset(&t, 0, sizeof(t));
        t.img = g_img;
        submit_objects(&g_r[0], &cam);
        e_arena_reset(&g_frame_arena[0]);
        e_renderer_frame(&g_r[0], &cam, e_engine_world(e), &g_frame_arena[0], img_band,
                         img_present, &t, &g_st[0]);
        E_CHECK_EQ_INT(t.bad, 0);
        E_CHECK_EQ_INT(t.calls, E_BAND_COUNT);
        for (y = 0; y < IMG_H; y++) {
            for (x = 0; x < IMG_W; x++) {
                e_color c = g_img[y * IMG_W + x];
                int in = x >= IMG_X && x < IMG_X + E_SCREEN_W && y >= IMG_Y &&
                         y < IMG_Y + E_SCREEN_H;
                if (in) diff += c != g_frame[0][(y - IMG_Y) * E_SCREEN_W + (x - IMG_X)];
                else outside += c != CANARY;
            }
        }
        E_CHECK_EQ_INT(diff, 0);
        E_CHECK_EQ_INT(outside, 0);
    }
    e_ai_set_enabled(e, 1);
}
