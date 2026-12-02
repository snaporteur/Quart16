/*
 * test_city.c - the open world on the 256 m city of data.c: the PVS
 * never hides a visible pixel, the active chunks follow the camera across the
 * map, and the engine RAM does not depend on the map.
 *
 * data.c and the game (game.c and the g_*.c modules, tests/game_unity.h) are
 * built here by inclusion (they are not linked into the tests), so the walk
 * uses the real follow camera of the game.
 *
 * Besides the engine (e_init / e_update / e_render, PVS on), the tests run two
 * extra renderers of their own on the engine's camera and world, one with the
 * PVS and one without, in a static arena outside the engine heap. Both draw
 * the same frame; any pixel that differs would be a chunk the PVS hid wrongly.
 *
 * Set E_TEST_PPM_DIR to a directory to save frames of the city as PPM images
 * (open_*.ppm):
 *     E_TEST_PPM_DIR=/tmp ./build/test_city
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_rendering.h"

#include "city/data.c"
#include "game_unity.h"

#include <math.h>
#include <time.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)
#define DT E_FX_FRAC(1, 30)

static const double PI = 3.14159265358979323846;

/* ------------------------------------------------------------------------- */
/* Frames                                                                    */
/* ------------------------------------------------------------------------- */

static e_color g_frame[2][E_SCREEN_W * E_SCREEN_H];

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

static void write_ppm(const char *name, const e_color *frame)
{
    const char *dir = getenv("E_TEST_PPM_DIR");
    char path[1024];
    FILE *f;
    int i;
    if (dir == NULL) return;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if (f == NULL) return;
    fprintf(f, "P6\n%d %d\n255\n", E_SCREEN_W, E_SCREEN_H);
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) {
        unsigned char rgb[3];
        rgb[0] = E_COLOR_R8(frame[i]);
        rgb[1] = E_COLOR_G8(frame[i]);
        rgb[2] = E_COLOR_B8(frame[i]);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* ------------------------------------------------------------------------- */
/* Two reference renderers (PVS on / off) outside the engine heap            */
/* ------------------------------------------------------------------------- */

#if E_FAR_VIEW
static e_color g_saved[E_SCREEN_W * E_SCREEN_H];
#endif
static uint8_t g_mem[2][E_HEAP_SIZE];
static e_arena g_persist[2], g_frame_arena[2];
static e_renderer g_r[2];   /* [0] with the PVS, [1] without */
static e_stats g_st[2];

static void refs_init(void)
{
    int k;
    for (k = 0; k < 2; k++) {
        e_arena_init(&g_persist[k], g_mem[k], E_HEAP_SIZE / 3);
        e_arena_init(&g_frame_arena[k], g_mem[k] + E_HEAP_SIZE / 3, E_HEAP_SIZE - E_HEAP_SIZE / 3);
        E_REQUIRE(e_renderer_init(&g_r[k], &g_game_data, &g_persist[k]));
        g_r[k].use_pvs = (uint8_t)(k == 0);
    }
}

/* Renders the engine's camera with both reference renderers (the player box
 * at its body when `player`) and returns the number of differing pixels. */
static long render_refs(e_engine *e, int player)
{
    long diff = 0;
    int k, i;
    for (k = 0; k < 2; k++) {
        target t;
        t.frame = g_frame[k];
        t.next_y = 0;
        t.bad = 0;
        if (player) {
            const e_actor *pl = g_player();
            e_renderer_submit(&g_r[k], DATA_PLAYER_PREFAB, e_v3(pl->body.x, pl->body.y, pl->body.z),
                              pl->heading);
        }
        e_arena_reset(&g_frame_arena[k]);
        memset(&g_st[k], 0, sizeof(g_st[k]));
        e_renderer_frame(&g_r[k], e_engine_camera(e), e_engine_world(e), &g_frame_arena[k], NULL,
                         present_band, &t, &g_st[k]);
        E_CHECK_EQ_INT(t.bad, 0);
    }
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) diff += g_frame[0][i] != g_frame[1][i];
    return diff;
}

static uint32_t g_rng = 12345u;
static double rnd(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return (double)(g_rng >> 8) / 16777216.0;
}

static e_angle deg_to_angle(double d)
{
    return (e_angle)(int32_t)floor(d * 65536.0 / 360.0 + 0.5);
}

/* ------------------------------------------------------------------------- */
/* Tests                                                                     */
/* ------------------------------------------------------------------------- */

/* The map and the PVS data are what the engine expects. */
E_TEST(city_data)
{
    unsigned i, k;
    E_CHECK_EQ_INT(g_game_data.chunks_w, 8);
    E_CHECK_EQ_INT(g_game_data.chunks_h, 8);
    for (i = 0; i < 64u; i++) {
        const e_chunk *ch = &g_game_data.chunks[i];
        E_REQUIRE(ch->pvs != NULL);
        E_CHECK_EQ_INT(ch->npvs, E_PVS_MASKS);
        /* A chunk always sees itself, and never a chunk outside the map. */
        for (k = 0; k < E_PVS_MASKS; k++) {
            int cx = (int)(i % 8), cz = (int)(i / 8), b;
            E_CHECK(ch->pvs[k] & (1u << 4));
#if E_FAR_VIEW
            E_REQUIRE(ch->pvs_far != NULL);
            E_CHECK(ch->pvs_far[k] & (1u << 12));
#endif
            for (b = 0; b < 9; b++) {
                int x = cx + b % 3 - 1, z = cz + b / 3 - 1;
                if (x < 0 || z < 0 || x >= 8 || z >= 8) E_CHECK(!(ch->pvs[k] & (1u << b)));
            }
        }
    }
}

/* Random cameras all over the city, below E_PVS_EYE_MAX and outside the
 * buildings: the frame with the PVS is pixel-identical to the frame without,
 * and the PVS does skip chunks of the frustum. */
static void pvs_hides_nothing(int far_view)
{
    e_engine *e = e_init(&g_game_data);
    const e_world *w;
    e_camera *cam;
    long frames = 0, culled_frames = 0, culled = 0, drawn[2] = { 0, 0 }, bad_frames = 0;
    long tris[2] = { 0, 0 };
    int n;
    E_REQUIRE(e != NULL);
    refs_init();
    if (far_view) E_CHECK(e_set_far_view(e, 1));
    w = e_engine_world(e);
    cam = e_engine_camera(e);
    for (n = 0; n < 8000; n++) {
        double x = 2 + rnd() * 252, z = 2 + rnd() * 252;
        e_fx floor_y = e_world_floor_under(w, FX(x), FX(z), FX(0.3));
        double y = TO_D(floor_y) + 0.3 + rnd() * (10.0 - TO_D(floor_y) - 0.3);
        long diff;
        if (TO_D(floor_y) > 3.0) continue; /* inside a building */
        if (n % 3 == 0) y = TO_D(floor_y) + 0.5 + rnd() * 4.0; /* street level */
        cam->pos = e_v3(FX(x), FX(y), FX(z));
        cam->yaw = deg_to_angle(rnd() * 360);
        cam->pitch = deg_to_angle(-60 + rnd() * 80);
        diff = render_refs(e, 0);
        frames++;
        if (diff != 0) {
            if (bad_frames < 5)
                fprintf(stderr, "    %ld pixels differ at (%.2f, %.2f, %.2f) yaw %u pitch %d\n",
                        diff, x, y, z, cam->yaw, (int16_t)cam->pitch);
            bad_frames++;
        }
        E_CHECK_EQ_INT(g_st[0].tris_dropped, 0);
        E_CHECK_EQ_INT(g_st[1].tris_dropped, 0);
        drawn[0] += (long)g_st[0].chunks_drawn;
        drawn[1] += (long)g_st[1].chunks_drawn;
        tris[0] += (long)g_st[0].tris_drawn;
        tris[1] += (long)g_st[1].tris_drawn;
        culled += (long)g_r[0].pvs_culled;
        culled_frames += g_r[0].pvs_culled > 0;
    }
    printf("  %ld random cameras: chunks drawn %.2f with the PVS, %.2f without (%ld frames cull "
           "some); tris drawn %.0f / %.0f\n",
           frames, (double)drawn[0] / (double)frames, (double)drawn[1] / (double)frames,
           culled_frames, (double)tris[0] / (double)frames, (double)tris[1] / (double)frames);
    E_CHECK(frames > 4000);
    E_CHECK_EQ_INT(bad_frames, 0);
    E_CHECK_EQ_INT(drawn[0] + culled, drawn[1]);
    E_CHECK(culled_frames > frames / 10);
}

E_TEST(pvs_never_hides_a_visible_pixel)
{
    pvs_hides_nothing(0);
}

#if E_FAR_VIEW
E_TEST(far_pvs_never_hides_a_visible_pixel)
{
    pvs_hides_nothing(1);
}

/* The far view is switched while the game runs: the window, the distance and
 * the picture follow, and switching back gives the first picture again. Nothing
 * drawn goes over the limits of the frame. */
E_TEST(the_far_view_is_switched_at_run_time)
{
    e_engine *e = e_init(&g_game_data);
    const e_world *w;
    e_camera *cam;
    target t;
    int k;
    E_REQUIRE(e != NULL);
    w = e_engine_world(e);
    cam = e_engine_camera(e);
    E_CHECK_EQ_INT(e_far_view(e), E_FAR_VIEW == 2);
    E_CHECK(e_set_far_view(e, 0));
    cam->pos = e_v3(FX(131), FX(3), FX(108));
    cam->yaw = deg_to_angle(-90);
    cam->pitch = deg_to_angle(-5);
    for (k = 0; k < 3; k++) {
        E_CHECK(e_set_far_view(e, k == 1));
        E_CHECK_EQ_INT(e_far_view(e), k == 1);
        E_CHECK_EQ_INT(e_world_draw_distance(w), k == 1 ? E_FX(52) : E_FX(26));
        t.frame = g_frame[k == 1];
        t.next_y = 0;
        t.bad = 0;
        e_render(e, present_band, &t);
        E_CHECK_EQ_INT(e_world_active_count(w), k == 1 ? 25 : 9);
        E_CHECK_EQ_INT(e_get_stats(e)->tris_dropped, 0);
        write_ppm(k == 1 ? "far_on.ppm" : "far_off.ppm", t.frame);
        if (k == 0) memcpy(g_saved, g_frame[0], sizeof(g_saved));
    }
    E_CHECK(memcmp(g_frame[0], g_saved, sizeof(g_saved)) == 0);
    E_CHECK(memcmp(g_frame[0], g_frame[1], sizeof(g_saved)) != 0);
    /* A change of scene keeps it. */
    E_CHECK(e_set_far_view(e, 1));
    E_CHECK(e_set_scene(e, &g_game_data));
    E_CHECK_EQ_INT(e_far_view(e), 1);
    E_CHECK_EQ_INT(e_world_active_count(w), 25);
}
#endif

/* A block of buildings hides the chunks behind it: on the south sidewalk of a
 * block of row 2 (cell (86, 72), chunk (5, 2)), 2.9 m up and looking south
 * along the road, the blocks of row 3 hide two chunks of the frustum. */
E_TEST(a_building_block_hides_a_chunk)
{
    e_engine *e = e_init(&g_game_data);
    e_camera *cam;
    long diff;
    E_REQUIRE(e != NULL);
    refs_init();
    cam = e_engine_camera(e);
    cam->pos = e_v3(FX(173.28), FX(2.88), FX(145.41));
    cam->yaw = 35283;    /* 194 degrees: south, a little east */
    cam->pitch = 974;    /* 5 degrees up */
    diff = render_refs(e, 0);
    write_ppm("open_hidden_chunk.ppm", g_frame[0]);
    printf("  hidden chunk view: chunks %u with the PVS (%u culled), %u without; tris %u / %u\n",
           g_st[0].chunks_drawn, g_r[0].pvs_culled, g_st[1].chunks_drawn, g_st[0].tris_drawn,
           g_st[1].tris_drawn);
    E_CHECK_EQ_INT(diff, 0);
    E_CHECK(g_r[0].pvs_culled >= 2);
    E_CHECK(g_st[0].tris_drawn * 2 < g_st[1].tris_drawn);
}

/* Frames from several player positions, through the game. */
E_TEST(frames_of_the_city)
{
    static const struct {
        const char *name;
        double x, z, yaw;  /* yaw in degrees clockwise on the map, 0 = north */
    } spots[] = {
        { "open_spawn.ppm", 131, 108, 90 },          /* spawn, east along the middle road */
        { "open_t_junction.ppm", 92, 108, 0 },       /* a north-south road ending in a T */
        { "open_park_ramp.ppm", 10, 124, 90 },       /* the park of row 2, ramp ahead */
        { "open_built_road.ppm", 92, 52, 90 },       /* a road built over ahead */
        { "open_ring_road.ppm", 4, 140, 180 },       /* the west ring road */
        { "open_corner.ppm", 250, 250, 315 },        /* south-east corner of the map */
    };
    unsigned k;
    for (k = 0; k < E_ARRAY_COUNT(spots); k++) {
        e_engine *e = e_init(&g_game_data);
        g_state *s = g_get_state();
        e_actor *pl = g_player();
        e_input in;
        const e_stats *st;
        target t;
        int i;
        E_REQUIRE(e != NULL);
        pl->body.x = FX(spots[k].x);
        pl->body.z = FX(spots[k].z);
        pl->body.y = e_world_floor_under(e_engine_world(e), pl->body.x, pl->body.z, pl->body.half_w);
        pl->heading = deg_to_angle(-spots[k].yaw);
        s->cam.snap = 1;
        memset(&in, 0, sizeof(in));
        for (i = 0; i < 30; i++) {
            e_update(e, &in, DT);
            t.frame = g_frame[0];
            t.next_y = 0;
            t.bad = 0;
            e_render(e, present_band, &t);
        }
        st = e_get_stats(e);
        write_ppm(spots[k].name, g_frame[0]);
        printf("  %-22s tris %4u, instances %3u, chunks %u, heap persistent %u + frame peak %u\n",
               spots[k].name, st->tris_drawn, st->instances_drawn, st->chunks_drawn,
               st->heap_persistent_used, st->heap_frame_peak);
        E_CHECK_EQ_INT(t.bad, 0);
        E_CHECK_EQ_INT(st->tris_dropped, 0);
        E_CHECK(st->tris_drawn > 20);
        E_CHECK(st->heap_persistent_used + st->heap_frame_peak + 16384u <= st->heap_capacity);
    }
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static double now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

/* A drive around the city at 15 m/s with the follow camera: the active chunks
 * follow the camera, no frame drops a triangle, the PVS frames match the
 * frames without it, and the cost of a frame where the camera enters another
 * chunk is no different from the others. */
E_TEST(drive_across_the_city)
{
    /* Road centres (metres), a loop over the ring road and inner streets. */
    static const double route[][2] = {
        { 131, 108 }, { 252, 108 }, { 252, 252 }, { 4, 252 }, { 4, 4 }, { 56, 4 },
        { 56, 52 }, { 80, 52 }, { 80, 108 }, { 131, 108 },
    };
#define MAX_FRAMES 4000
    static uint32_t tris[2][MAX_FRAMES], chunks[2][MAX_FRAMES];
    static double t_cross = 0, t_other = 0;
    long n_cross = 0, n_other = 0, bad = 0, nf = 0, i;
    double worst_us = 0;
    e_engine *e = e_init(&g_game_data);
    g_state *s = g_get_state();
    e_actor *pl = g_player();
    const e_world *w;
    e_input in;
    int seg, prev_x0 = -1, prev_z0 = -1;
    size_t peak = 0;
    E_REQUIRE(e != NULL);
    refs_init();
    w = e_engine_world(e);
    memset(&in, 0, sizeof(in));
    s->cam.snap = 1;

    for (seg = 0; seg + 1 < (int)E_ARRAY_COUNT(route); seg++) {
        double ax = route[seg][0], az = route[seg][1];
        double bx = route[seg + 1][0], bz = route[seg + 1][1];
        double len = hypot(bx - ax, bz - az), d;
        e_angle heading = (e_angle)(int32_t)floor(atan2(-(bx - ax), -(bz - az)) * 32768.0 / PI + 0.5);
        for (d = 0; d < len && nf < MAX_FRAMES; d += 0.5) {
            target t;
            double t0, us;
            int crossed;
            pl->body.x = FX(ax + (bx - ax) * d / len);
            pl->body.z = FX(az + (bz - az) * d / len);
            pl->body.y = e_world_floor_under(w, pl->body.x, pl->body.z, pl->body.half_w);
            pl->body.vy = 0;
            pl->heading = heading;
            e_update(e, &in, DT);
            t.frame = g_frame[0];
            t.next_y = 0;
            t.bad = 0;
            t0 = now_us();
            e_render(e, present_band, &t);
            us = now_us() - t0;
            crossed = w->active_x0 != prev_x0 || w->active_z0 != prev_z0;
            prev_x0 = w->active_x0;
            prev_z0 = w->active_z0;
            if (nf > 10) {
                if (crossed) {
                    t_cross += us;
                    n_cross++;
                } else {
                    t_other += us;
                    n_other++;
                }
                if (us > worst_us) worst_us = us;
            }
            E_CHECK_EQ_INT(e_get_stats(e)->tris_dropped, 0);
            if (e_get_stats(e)->heap_frame_peak > peak) peak = e_get_stats(e)->heap_frame_peak;
            if (nf == 400) write_ppm("open_drive.ppm", g_frame[0]);

            /* The same frame with and without the PVS. */
            {
                long diff = render_refs(e, 1);
                if (diff != 0) {
                    const e_camera *c = e_engine_camera(e);
                    if (bad == 0) {
                        fprintf(stderr,
                                "    frame %ld: %ld pixels differ, camera (%.2f, %.2f, %.2f) yaw %u "
                                "pitch %d, %u chunks culled\n",
                                nf, diff, TO_D(c->pos.x), TO_D(c->pos.y), TO_D(c->pos.z), c->yaw,
                                (int16_t)c->pitch, g_r[0].pvs_culled);
                        write_ppm("open_diff_pvs.ppm", g_frame[0]);
                        write_ppm("open_diff_nopvs.ppm", g_frame[1]);
                    }
                    bad++;
                }
            }
            for (i = 0; i < 2; i++) {
                tris[i][nf] = g_st[i].tris_drawn;
                chunks[i][nf] = g_st[i].chunks_drawn;
            }
            nf++;
        }
    }
    {
        double sum[2][2] = { { 0, 0 }, { 0, 0 } };
        for (i = 0; i < nf; i++) {
            int k;
            for (k = 0; k < 2; k++) {
                sum[k][0] += tris[k][i];
                sum[k][1] += chunks[k][i];
            }
        }
        for (i = 0; i < 2; i++) {
            qsort(tris[i], (size_t)nf, sizeof(uint32_t), cmp_u32);
            qsort(chunks[i], (size_t)nf, sizeof(uint32_t), cmp_u32);
        }
        printf("  drive: %ld frames over %d segments, %ld chunk crossings\n", nf, seg, n_cross);
        for (i = 0; i < 2; i++) {
            printf("  %-11s tris drawn median %u p95 %u max %u (mean %.0f); chunks drawn median %u "
                   "max %u (mean %.2f)\n",
                   i == 0 ? "PVS:" : "no PVS:", tris[i][nf / 2], tris[i][nf * 95 / 100],
                   tris[i][nf - 1], sum[i][0] / (double)nf, chunks[i][nf / 2], chunks[i][nf - 1],
                   sum[i][1] / (double)nf);
        }
        printf("  host e_render: %.0f us on crossing frames, %.0f us on the others, worst %.0f us; "
               "frame peak %u B\n",
               t_cross / (double)(n_cross ? n_cross : 1), t_other / (double)(n_other ? n_other : 1),
               worst_us, (unsigned)peak);
    }
    E_CHECK(nf > 1500);
    E_CHECK(n_cross >= 10);
    E_CHECK_EQ_INT(bad, 0);
    /* A crossing costs no more than an ordinary frame (generous: host timing). */
    E_CHECK(t_cross / (double)n_cross < 2.0 * t_other / (double)n_other + 200.0);
}

/* The camera never ends up on a roof. The risky case is the 20 m building north
 * of the street at z = 44..48 (cell (66, 22)): a player at (132, 44) facing
 * south straddles its south wall, so the floor under that footprint is the roof
 * (20.25 m), which would put the camera at ~23 m looking at the sky. g_place
 * keeps the footprint in the street, and the follow camera stays within its
 * orbit of the head everywhere in the city. */
E_TEST(camera_never_climbs_onto_a_roof)
{
    e_engine *e = e_init(&g_game_data);
    e_actor *pl = g_player();
    const e_world *w;
    const e_camera *cam;
    e_input in;
    double worst = -1e9;
    long spots = 0, high = 0, in_wall = 0;
    int i, q;
    E_REQUIRE(e != NULL);
    w = e_engine_world(e);
    cam = e_engine_camera(e);
    memset(&in, 0, sizeof(in));

    /* That spot: the player stands in the street, against the wall. */
    g_place(e, FX(132), FX(44), deg_to_angle(180));
    for (i = 0; i < 30; i++) e_update(e, &in, DT);
    E_CHECK(pl->body.y < E_FX(1));
    E_CHECK_NEAR(TO_D(pl->body.z), 44.25, 0.01);
    E_CHECK(cam->pos.y <= pl->body.y + G_PLAYER_HEAD + G_CAM_DIST + G_CAM_FLOOR_GAP);
    E_CHECK(cam->pos.y > e_world_height_at(w, cam->pos.x, cam->pos.z));

    /* Every street spot of the map (3 m grid, 8 headings), at 10 fps (the
     * dt clamp of the device front-ends) with the lag on: walk 1 s, stop. */
    for (q = 0; q < 8; q++) {
        double x, z;
        for (z = 1; z < 256; z += 3) {
            for (x = 1; x < 256; x += 3) {
                e_fx head;
                if (e_world_floor_under(w, FX(x), FX(z), G_PLAYER_HALF_W) > E_FX(3)) continue;
                g_place(e, FX(x), FX(z), (e_angle)(q * 8192));
                for (i = 0; i < 15; i++) {
                    in.held = i < 10 ? E_BTN_UP : 0;
                    e_update(e, &in, E_FX_FRAC(1, 10));
                    head = pl->body.y + G_PLAYER_HEAD;
                    if (TO_D(cam->pos.y - head) > worst) worst = TO_D(cam->pos.y - head);
                    if (cam->pos.y > head + G_CAM_DIST + G_CAM_FLOOR_GAP) high++;
                    if (e_cell_top(e_world_cell_at_pos(w, cam->pos.x, cam->pos.z)) >= cam->pos.y)
                        in_wall++;
                }
                spots++;
            }
        }
    }
    printf("  roof sweep: %ld spots x 15 frames, camera at most %.2f m above the head\n", spots,
           worst);
    E_CHECK(spots > 1000);
    E_CHECK_EQ_INT(high, 0);
    E_CHECK_EQ_INT(in_wall, 0);
}

/* The intro (tests/assets/cutscenes/intro.cutscene.json), as the gamestates start it: it
 * plays within the frame budgets and leaves the game as it starts without it. */
E_TEST(the_intro_fits_the_budgets)
{
    e_engine *e;
    e_input in;
    target t = { g_frame[0], 0, 0 };
    uint32_t drops = 0;
    int i, waits = 0;
    e = e_init(&g_game_data);
    E_REQUIRE(e != NULL);
    E_CHECK(g_cutscene_play(e, DATA_CUTSCENE_INTRO));
    for (i = 0; i < 600 && g_get_state()->cutscene; i++) {
        int press = e_cutscene_waiting(e);
        waits += press;
        in.held = press ? E_BTN_A : 0u;
        in.pressed = in.held;
        e_update(e, &in, E_FX_FRAC(1, 24));
        t.next_y = 0;
        e_render(e, present_band, &t);
        drops += e_get_stats(e)->tris_dropped;
    }
    E_CHECK(!g_get_state()->cutscene);
    E_CHECK_EQ_INT(t.bad, 0);
    E_CHECK_EQ_INT(drops, 0);
    E_CHECK_EQ_INT(waits, 1);
    E_CHECK(i > 12 * 24 && i < 13 * 24);
    E_CHECK_EQ_INT(g_player()->body.x, g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(g_player()->body.z, g_game_data.spawn_pos[2]);
    E_CHECK_EQ_INT(g_player()->heading, g_game_data.spawn_yaw);
}
