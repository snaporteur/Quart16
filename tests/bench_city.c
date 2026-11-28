/*
 * bench_city.c - host benchmark of whole city frames (task T10): e_render time per frame and
 * the per-frame counters of the band rasterizer and the pipeline.
 *
 * Not a test (the name does not match tests/test_*.c, so CMake does not build it). Build it
 * from the repository root with the release flags, twice: without E_PROFILE_RASTER for the
 * times, with it for the raster counters (the profile's own clock reads cost time):
 *
 *     cc -O2 -std=c99 -DNDEBUG -Isrc -I. -Itests tests/bench_city.c src/e_*.c \
 *        -o build/bench_city -lm
 *     cc -O2 -std=c99 -DNDEBUG -DE_PROFILE_RASTER -Isrc -I. -Itests tests/bench_city.c \
 *        src/e_*.c -o build/bench_city_prof -lm
 *     ./build/bench_city && ./build/bench_city_prof
 *
 * Two scenarios, both on the city of data.c with the real game (tests/game_unity.h):
 *   - "drive": the player moved along the drive route of test_city (ring road and inner
 *     streets, 0.5 m per frame) with the follow camera, the AI on;
 *   - "random": 3000 random cameras anywhere on the map, 0.3 to 25 m up, any yaw, pitch
 *     -80..+20 degrees (above E_PVS_EYE_MAX the PVS is off, like the debug camera): the
 *     worst case of the per-frame buffers.
 * Each scenario runs 3 times; the times are the best run. Host figures: they rank the
 * changes, they say nothing absolute about the SH4.
 */
#include "e_engine.h"
#include "e_raster.h"

#include "../data.c"
#include "game_unity.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define DT E_FX_FRAC(1, 30)
#define RUNS 3

static const double PI = 3.14159265358979323846;

uint32_t e_platform_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static double now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];
static uint32_t g_hash;

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    int i;
    (void)user;
    memcpy(g_frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
    for (i = 0; i < E_SCREEN_W * h; i++) g_hash = (g_hash ^ pixels[i]) * 16777619u;
}

typedef struct totals {
    long frames;
    double render_us, raster_us, present_us;
    double setups, clips, tris;
    uint32_t tris_max, verts_max, bins_max, peak_max, dropped;
} totals;

static void account(totals *t, double us, const e_stats *st)
{
    t->frames++;
    t->render_us += us;
    t->raster_us += st->stage_us[E_STAGE_RASTER];
    t->present_us += st->stage_us[E_STAGE_PRESENT];
    t->setups += e_raster_profile.tris;
    t->clips += e_raster_profile.clips;
    t->tris += st->tris_drawn;
    if (st->tris_drawn > t->tris_max) t->tris_max = st->tris_drawn;
    if (st->verts_drawn > t->verts_max) t->verts_max = st->verts_drawn;
    if (st->bin_entries > t->bins_max) t->bins_max = st->bin_entries;
    if (st->heap_frame_peak > t->peak_max) t->peak_max = st->heap_frame_peak;
    t->dropped += st->tris_dropped;
}

static double timed_render(e_engine *e)
{
    double t0;
    memset(&e_raster_profile, 0, sizeof(e_raster_profile));
    t0 = now_us();
    e_render(e, present_band, NULL);
    return now_us() - t0;
}

static void drive(totals *t)
{
    static const double route[][2] = {
        { 131, 108 }, { 252, 108 }, { 252, 252 }, { 4, 252 }, { 4, 4 }, { 56, 4 },
        { 56, 52 }, { 80, 52 }, { 80, 108 }, { 131, 108 },
    };
    g_cutscene_set_intro(0);
    e_engine *e = e_init(&g_game_data);
    g_state *s = g_get_state();
    g_character *pl = g_player();
    const e_world *w = e_engine_world(e);
    e_input in;
    int seg;
    memset(&in, 0, sizeof(in));
    s->cam_snap = 1;
    for (seg = 0; seg + 1 < (int)E_ARRAY_COUNT(route); seg++) {
        double ax = route[seg][0], az = route[seg][1];
        double bx = route[seg + 1][0], bz = route[seg + 1][1];
        double len = hypot(bx - ax, bz - az), d;
        e_angle heading = (e_angle)(int32_t)floor(atan2(-(bx - ax), -(bz - az)) * 32768.0 / PI + 0.5);
        for (d = 0; d < len; d += 0.5) {
            double us;
            pl->body.x = FX(ax + (bx - ax) * d / len);
            pl->body.z = FX(az + (bz - az) * d / len);
            pl->body.y = e_world_floor_under(w, pl->body.x, pl->body.z, pl->body.half_w);
            pl->body.vy = 0;
            pl->heading = heading;
            e_update(e, &in, DT);
            us = timed_render(e);
            account(t, us, e_get_stats(e));
        }
    }
}

static uint32_t g_rng;
static double rnd(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return (double)(g_rng >> 8) / 16777216.0;
}

static void random_views(totals *t)
{
    g_cutscene_set_intro(0);
    e_engine *e = e_init(&g_game_data);
    const e_world *w = e_engine_world(e);
    e_camera *cam = e_engine_camera(e);
    int n;
    g_rng = 4242u;
    g_ai_set_enabled(0);
    for (n = 0; n < 3000; n++) {
        double x = 2 + rnd() * 252, z = 2 + rnd() * 252;
        double floor_y = (double)e_world_floor_under(w, FX(x), FX(z), FX(0.3)) / 65536.0;
        double y = floor_y + 0.3 + rnd() * 25.0, us;
        cam->pos = e_v3(FX(x), FX(y), FX(z));
        cam->yaw = (e_angle)(uint32_t)(rnd() * 65536.0);
        cam->pitch = (e_angle)(int32_t)floor((-80 + rnd() * 100) * 65536.0 / 360.0);
        us = timed_render(e);
        account(t, us, e_get_stats(e));
    }
    g_ai_set_enabled(1);
}

static void report(const char *name, void (*fn)(totals *))
{
    totals best, t;
    int k;
    uint32_t hash = 0;
    for (k = 0; k < RUNS; k++) {
        memset(&t, 0, sizeof(t));
        g_hash = 2166136261u;
        fn(&t);
        if (k == 0 || t.render_us < best.render_us) best = t;
        if (k == 0) hash = g_hash;
        else if (g_hash != hash) printf("  (%s: frames differ between runs)\n", name);
    }
    printf("%-7s %5ld frames  host e_render %7.1f us/frame (raster %6.1f, present %5.1f)\n", name,
           best.frames, best.render_us / best.frames, best.raster_us / best.frames,
           best.present_us / best.frames);
    printf("        tris mean %.0f max %u; verts max %u; bins max %u; frame arena peak %u B; "
           "dropped %u\n",
           best.tris / best.frames, best.tris_max, best.verts_max, best.bins_max, best.peak_max,
           best.dropped);
#if defined(E_PROFILE_RASTER)
    printf("        tri x band setups %.1f/frame, guard-band clips %.2f/frame\n",
           best.setups / best.frames, best.clips / best.frames);
#endif
    printf("        frame hash %08x\n", hash);
}

int main(void)
{
    printf("tinyengine city host benchmark (%s)\n",
#if defined(E_PROFILE_RASTER)
           "E_PROFILE_RASTER"
#else
           "no profile"
#endif
    );
    report("drive", drive);
    report("random", random_views);
    return 0;
}
