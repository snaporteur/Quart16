/*
 * test_rendering.c - the frame pipeline: near clipping, and e_init / e_render
 * on the small test map (generated small/data.c) and hand-built variants of it.
 *
 * Set E_TEST_PPM_DIR to a directory to also save the rendered views as PPM
 * images (city_default.ppm, ...), for looking at them:
 *     E_TEST_PPM_DIR=/tmp ./build/test_rendering
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_rendering.h"

/* The generated sample data is not linked into the tests: build it here. */
#include "small/data.c"

#include <math.h>

E_TEST_GAME_STUBS()

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

/* ------------------------------------------------------------------------- */
/* Near clipping                                                             */
/* ------------------------------------------------------------------------- */

static e_clipv cv(double x, double y, double z, double u, double v)
{
    e_clipv c;
    c.p = e_v3(FX(x), FX(y), FX(z));
    c.u = FX(u);
    c.v = FX(v);
    return c;
}

/* Area of a polygon of view-space points projected on the X/Z plane. */
static double poly_area_xz(const e_clipv *p, int n)
{
    double a = 0;
    int k;
    for (k = 0; k < n; k++) {
        const e_clipv *q = &p[(k + 1) % n];
        a += TO_D(p[k].p.x) * TO_D(q->p.z) - TO_D(q->p.x) * TO_D(p[k].p.z);
    }
    return a / 2;
}

E_TEST(clip_near_counts)
{
    e_clipv in[3], out[4];
    in[0] = cv(0, 0, 5, 0, 0);
    in[1] = cv(1, 0, 6, 0, 0);
    in[2] = cv(0, 1, 7, 0, 0);
    E_CHECK_EQ_INT(e_clip_near(in, out), 3); /* all in front */
    in[0] = cv(0, 0, -1, 0, 0);
    in[1] = cv(1, 0, -2, 0, 0);
    in[2] = cv(0, 1, 0.2, 0, 0);
    E_CHECK_EQ_INT(e_clip_near(in, out), 0); /* all behind */
    in[2] = cv(0, 1, 3, 0, 0);
    E_CHECK_EQ_INT(e_clip_near(in, out), 3); /* one in front */
    in[1] = cv(1, 0, 4, 0, 0);
    E_CHECK_EQ_INT(e_clip_near(in, out), 4); /* two in front */
    /* Exactly on the near plane counts as in front. */
    in[0] = cv(0, 0, 0.25, 0, 0);
    E_CHECK_EQ_INT(e_clip_near(in, out), 3);
}

E_TEST(clip_near_keeps_the_front_part)
{
    /* Floor triangles (Y = -1.5) crossing the near plane, area checked
     * against the exact clipped polygon (a half-plane cut of a triangle). */
    static const double tris[][3][2] = {
        { { -2, -1 }, { 3, 3 }, { -1, 4 } },
        { { -2, 6 }, { 0.1, -3 }, { 2, 6 } },
        { { 0, -5 }, { 4, 0.3 }, { -4, 0.3 } },
        { { -10, 0.24 }, { 10, 0.26 }, { 0, 20 } },
    };
    unsigned t;
    for (t = 0; t < E_ARRAY_COUNT(tris); t++) {
        e_clipv in[3], out[4];
        double ref[8][2], area_ref = 0;
        int n, k, m = 0;
        for (k = 0; k < 3; k++) in[k] = cv(tris[t][k][0], -1.5, tris[t][k][1], k * 8.0, 0);
        n = e_clip_near(in, out);
        E_REQUIRE(n >= 3);
        for (k = 0; k < n; k++) {
            E_CHECK(out[k].p.z >= E_NEAR);
            E_CHECK_EQ_INT(out[k].p.y, FX(-1.5));
        }
        /* Reference clip with doubles. */
        for (k = 0; k < 3; k++) {
            const double *a = tris[t][k], *b = tris[t][(k + 1) % 3];
            int ain = a[1] >= 0.25, bin = b[1] >= 0.25;
            if (ain) {
                ref[m][0] = a[0];
                ref[m][1] = a[1];
                m++;
            }
            if (ain != bin) {
                double s = (0.25 - a[1]) / (b[1] - a[1]);
                ref[m][0] = a[0] + (b[0] - a[0]) * s;
                ref[m][1] = 0.25;
                m++;
            }
        }
        E_CHECK_EQ_INT(n, m);
        for (k = 0; k < m; k++) {
            const double *q = ref[(k + 1) % m];
            area_ref += ref[k][0] * q[1] - q[0] * ref[k][1];
        }
        area_ref /= 2;
        E_CHECK_NEAR(poly_area_xz(out, n), area_ref, 1e-3 + fabs(area_ref) * 1e-4);
        /* Same winding as the input. */
        E_CHECK((poly_area_xz(out, n) > 0) == (poly_area_xz(in, 3) > 0));
    }
}

E_TEST(clip_near_interpolates_uv)
{
    e_clipv in[3], out[4];
    int n, k, found = 0;
    in[0] = cv(0, 0, -0.75, 0, 0);
    in[1] = cv(0, 0, 1.25, 32, 16);
    in[2] = cv(1, 0, 1.25, 32, 16);
    n = e_clip_near(in, out);
    E_REQUIRE(n == 4);
    for (k = 0; k < n; k++) {
        if (out[k].p.z == E_NEAR && out[k].p.x == 0) {
            /* half way from z = -0.75 to z = 1.25 */
            E_CHECK_NEAR(TO_D(out[k].u), 16.0, 1e-3);
            E_CHECK_NEAR(TO_D(out[k].v), 8.0, 1e-3);
            found = 1;
        }
    }
    E_CHECK(found);
}

E_TEST(clip_near_shared_edge_is_watertight)
{
    /* Two triangles sharing the edge A-B that crosses the near plane, given
     * in opposite directions: both must cut it at the same point. */
    e_clipv t1[3], t2[3], o1[4], o2[4];
    int n1, n2, i, j, shared = 0;
    e_clipv a = cv(0.3, -1.2, -0.7, 0, 0), b = cv(-0.9, -1.1, 3.3, 5, 5);
    t1[0] = a;
    t1[1] = b;
    t1[2] = cv(2, -1, 2, 0, 0);
    t2[0] = b;
    t2[1] = a;
    t2[2] = cv(-3, -1.4, 1, 0, 0);
    n1 = e_clip_near(t1, o1);
    n2 = e_clip_near(t2, o2);
    for (i = 0; i < n1; i++)
        for (j = 0; j < n2; j++)
            if (o1[i].p.z == E_NEAR && o2[j].p.z == E_NEAR && o1[i].p.x == o2[j].p.x &&
                o1[i].p.y == o2[j].p.y)
                shared++;
    E_CHECK_EQ_INT(shared, 1);
}

/* ------------------------------------------------------------------------- */
/* Frames of the sample city                                                 */
/* ------------------------------------------------------------------------- */

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];

/* Clear colour of the hole checks: the frame is rendered again with the sky
 * (the band clear colour) set to magenta. Full fog keeps the real sky colour
 * (it comes from the shade LUT), so a magenta pixel is one that no triangle
 * covered: a hole when it is surrounded by geometry. */
#define HOLE_SKY E_RGB(255, 0, 255)


typedef struct present_log {
    int calls;
    int next_y;
    int bad;
} present_log;

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    present_log *log = (present_log *)user;
    if (y != log->next_y || h != E_BAND_H || y + h > E_SCREEN_H) log->bad++;
    else memcpy(g_frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
    log->next_y = y + h;
    log->calls++;
}

static void write_ppm(const char *name)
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
        rgb[0] = E_COLOR_R8(g_frame[i]);
        rgb[1] = E_COLOR_G8(g_frame[i]);
        rgb[2] = E_COLOR_B8(g_frame[i]);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static const e_stats *render_once(e_engine *e, present_log *log)
{
    memset(log, 0, sizeof(*log));
    e_render(e, present_band, log);
    return e_get_stats(e);
}

/* Renders the view from pos towards target (with the player box at the spawn
 * point when `player`) on data d, into g_frame. */
static const e_stats *render_view(const e_game_data *d, const double pos[3],
                                  const double target[3], int player, present_log *log)
{
    e_engine *e = e_init(d);
    e_camera *cam;
    if (e == NULL) return NULL;
    cam = e_engine_camera(e);
    if (pos != NULL) {
        cam->pos = e_v3(FX(pos[0]), FX(pos[1]), FX(pos[2]));
        e_camera_look_at(cam, e_v3(FX(target[0]), FX(target[1]), FX(target[2])));
    }
    if (player) {
        e_draw_prefab(e, DATA_PLAYER_PREFAB,
                      e_v3(d->spawn_pos[0], d->spawn_pos[1], d->spawn_pos[2]), d->spawn_yaw);
    }
    return render_once(e, log);
}

/* g_game_data with a magenta clear colour, for the hole checks. */
static e_game_data hole_data(void)
{
    e_game_data d = g_game_data;
    d.sky_color = HOLE_SKY;
    return d;
}

static void print_stats(const char *what, const e_stats *s)
{
    printf("  %-12s tris submitted %u drawn %u dropped %u, verts %u, instances %u, "
           "chunks %u, heap persistent %u + frame peak %u of %u\n",
           what, s->tris_submitted, s->tris_drawn, s->tris_dropped, s->verts_transformed,
           s->instances_drawn, s->chunks_drawn, s->heap_persistent_used, s->heap_frame_peak,
           s->heap_capacity);
}

/* Pixels of rows [y0, y1) that are exactly the sky colour. */
static int sky_pixels(int y0, int y1)
{
    int n = 0, i;
    for (i = y0 * E_SCREEN_W; i < y1 * E_SCREEN_W; i++) n += g_frame[i] == g_game_data.sky_color;
    return n;
}

/* Holes: clear-colour pixels with covered pixels on both sides,
 * horizontally or vertically (a crack between triangles). Neighbours in full
 * fog do not count: beyond the far plane the ground is culled per polygon, so
 * its outline is ragged there, but it is the sky colour on both sides. */
static int covered(e_color c)
{
    return c != HOLE_SKY && c != g_game_data.sky_color;
}

static int hole_pixels(void)
{
    const e_color sky = HOLE_SKY;
    int n = 0, x, y;
    for (y = 1; y < E_SCREEN_H - 1; y++) {
        for (x = 1; x < E_SCREEN_W - 1; x++) {
            const e_color *p = &g_frame[y * E_SCREEN_W + x];
            if (*p != sky) continue;
            if ((covered(p[-1]) && covered(p[1])) ||
                (covered(p[-E_SCREEN_W]) && covered(p[E_SCREEN_W]))) {
                if (n < 8) fprintf(stderr, "    hole at (%d, %d)\n", x, y);
                n++;
            }
        }
    }
    return n;
}

E_TEST(init_rejects_bad_data)
{
    e_game_data bad = g_game_data;
    bad.version = E_ASSETS_VERSION + 1;
    E_CHECK(e_init(NULL) == NULL);
    E_CHECK(e_init(&bad) == NULL);
}

/* The fog range comes from the game data (the scene's fog), with the
 * E_FOG_START / E_DRAW_DISTANCE defaults when fog_end is 0. */
static uint64_t g_fog_arena_buf[(2u * E_SCREEN_W * E_BAND_H * 2u) / 8u + 64u];

static void fog_levels(const e_game_data *d, e_fx out[E_FOG_LEVELS])
{
    e_arena a;
    e_renderer r;
    e_arena_init(&a, g_fog_arena_buf, sizeof g_fog_arena_buf);
    E_REQUIRE(e_renderer_init(&r, d, &a));
    memcpy(out, r.fog_z, sizeof r.fog_z);
}

E_TEST(fog_range_comes_from_the_game_data)
{
    e_game_data d = g_game_data;
    e_fx z[E_FOG_LEVELS];
    int k;

    /* Compiled default: 12 m to 26 m, the same as the built-in defaults. */
    fog_levels(&d, z);
    E_CHECK_EQ_INT(z[1], E_FX(12) + (E_FX(14) * 1) / 30);
    d.fog_end = 0;
    {
        e_fx z0[E_FOG_LEVELS];
        fog_levels(&d, z0);
        for (k = 0; k < E_FOG_LEVELS; k++) E_CHECK_EQ_INT(z0[k], z[k]);
    }

    /* A short fog: level k starts at 4 + (2k - 1) / 30 * (10 - 4). */
    d.fog_start = E_FX(4);
    d.fog_end = E_FX(10);
    fog_levels(&d, z);
    E_CHECK_EQ_INT(z[0], 0);
    for (k = 1; k < E_FOG_LEVELS; k++) {
        E_CHECK_EQ_INT(z[k], E_FX(4) + (e_fx)(((int64_t)E_FX(6) * (2 * k - 1)) / 30));
    }
    E_CHECK(z[E_FOG_LEVELS - 1] < E_FX(10));

    /* Fog off: every level starts at the far plane. */
    d.fog_start = E_DRAW_DISTANCE;
    d.fog_end = E_DRAW_DISTANCE;
    fog_levels(&d, z);
    for (k = 1; k < E_FOG_LEVELS; k++) E_CHECK_EQ_INT(z[k], E_DRAW_DISTANCE);
}

E_TEST(render_default_view)
{
    e_engine *e = e_init(&g_game_data);
    present_log log;
    const e_stats *s;
    const e_camera *cam;
    int i;

    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);
    /* Behind the spawn point (31, 0, 24), heading south: 6 m north, 3 m up. */
    E_CHECK_NEAR(TO_D(cam->pos.x), 31.0, 1e-3);
    E_CHECK_NEAR(TO_D(cam->pos.y), 3.0, 1e-3);
    E_CHECK_NEAR(TO_D(cam->pos.z), 18.0, 1e-3);
    E_CHECK((int16_t)cam->pitch < 0);
    E_CHECK(e_engine_world(e)->data == &g_game_data);

    s = e_get_stats(e);
    E_CHECK_EQ_INT(s->heap_capacity, E_HEAP_SIZE);
    E_CHECK(s->heap_persistent_used >= 2u * 2u * E_SCREEN_W * E_BAND_H);

    for (i = 0; i < 3; i++) {
        s = render_once(e, &log);
        E_CHECK_EQ_INT(log.calls, E_BAND_COUNT);
        E_CHECK_EQ_INT(log.bad, 0);
    }
    write_ppm("city_default.ppm");
    print_stats("default", s);
    E_CHECK_EQ_INT(s->frame, 3);
    E_CHECK(s->tris_drawn > 100);
    E_CHECK(s->tris_drawn <= s->tris_submitted);
    E_CHECK_EQ_INT(s->tris_dropped, 0);
    E_CHECK(s->heap_persistent_used + s->heap_frame_peak <= s->heap_capacity);
    /* Margin: at least 16 KB of the heap is never touched. */
    E_CHECK(s->heap_persistent_used + s->heap_frame_peak + 16384u <= s->heap_capacity);
    /* The sky is at the top, the ground covers the lower part. */
    E_CHECK(sky_pixels(0, 10) > 0);
    E_CHECK_EQ_INT(sky_pixels(80, E_SCREEN_H), 0);
    {
        /* No crack anywhere (same view, magenta clear colour). */
        e_game_data hd = hole_data();
        E_REQUIRE(render_view(&hd, NULL, NULL, 0, &log) != NULL);
        E_CHECK_EQ_INT(hole_pixels(), 0);
    }
}

/* e_render_to: a target that gives some bands a strided image and
 * returns NULL for the others. The image gets exactly e_render's pixels, the
 * NULL bands reach present as usual, and the engine never writes outside the
 * frame's rectangle of the image. */
#define TGT_W 400
#define TGT_X 41
#define TGT_Y 2
#define TGT_CANARY 0x5A5Au

typedef struct tgt_log {
    e_color *img;
    int targets, presents, direct, bad;
} tgt_log;

static e_color g_tgt_img[TGT_W * (E_SCREEN_H + 4)];

static e_color *tgt_band(void *user, int y, int h, int *stride)
{
    tgt_log *t = (tgt_log *)user;
    t->targets++;
    if (h != E_BAND_H) t->bad++;
    if ((y / E_BAND_H) % 3 == 1) return NULL; /* bands 1 and 4: the engine's buffer */
    *stride = TGT_W;
    return t->img + (size_t)(TGT_Y + y) * TGT_W + TGT_X;
}

static void tgt_present(void *user, int y, int h, const e_color *pixels)
{
    tgt_log *t = (tgt_log *)user;
    t->presents++;
    if (pixels == t->img + (size_t)(TGT_Y + y) * TGT_W + TGT_X) {
        t->direct++;
    } else {
        /* A NULL band: the usual contiguous rows, copied into the image. */
        int r;
        for (r = 0; r < h; r++)
            memcpy(t->img + (size_t)(TGT_Y + y + r) * TGT_W + TGT_X, pixels + (size_t)r * E_SCREEN_W,
                   E_SCREEN_W * sizeof(e_color));
    }
}

E_TEST(render_to_a_band_target)
{
    e_engine *e = e_init(&g_game_data);
    present_log log;
    tgt_log t;
    int x, y, diff = 0, outside = 0;
    E_REQUIRE(e != NULL);
    render_once(e, &log);
    for (x = 0; x < (int)E_ARRAY_COUNT(g_tgt_img); x++) g_tgt_img[x] = TGT_CANARY;
    memset(&t, 0, sizeof(t));
    t.img = g_tgt_img;
    e_render_to(e, tgt_band, tgt_present, &t);
    E_CHECK_EQ_INT(t.bad, 0);
    E_CHECK_EQ_INT(t.targets, E_BAND_COUNT);
    E_CHECK_EQ_INT(t.presents, E_BAND_COUNT);
    E_CHECK_EQ_INT(t.direct, E_BAND_COUNT - 2);
    for (y = 0; y < E_SCREEN_H + 4; y++) {
        for (x = 0; x < TGT_W; x++) {
            e_color c = g_tgt_img[y * TGT_W + x];
            if (x >= TGT_X && x < TGT_X + E_SCREEN_W && y >= TGT_Y && y < TGT_Y + E_SCREEN_H)
                diff += c != g_frame[(y - TGT_Y) * E_SCREEN_W + (x - TGT_X)];
            else
                outside += c != TGT_CANARY;
        }
    }
    E_CHECK_EQ_INT(diff, 0);
    E_CHECK_EQ_INT(outside, 0);
    /* A NULL target callback is e_render. */
    memset(&log, 0, sizeof(log));
    e_render_to(e, NULL, present_band, &log);
    E_CHECK_EQ_INT(log.calls, E_BAND_COUNT);
    E_CHECK_EQ_INT(log.bad, 0);
}

typedef struct view_case {
    const char *name;
    double pos[3], target[3];
} view_case;

E_TEST(render_other_views)
{
    static const view_case views[] = {
        /* Over the crossroads, looking north-west at building_a (far: box LOD). */
        { "city_crossroads.ppm", { 34, 4, 34 }, { 20, 1, 20 } },
        /* High above the crossroads, looking south-east at building_a,
         * building_b and the ramp of the south-east chunk. */
        { "city_high.ppm", { 30, 16, 30 }, { 46, 0, 50 } },
        /* Low, on the north sidewalk of the east-west street, looking west. */
        { "city_street.ppm", { 60, 1.6, 27 }, { 40, 1.2, 27 } },
        /* At the foot of the ramp (x 42-50, z 48-52), looking up it, close
         * enough for its faces to cross the near plane. */
        { "city_ramp.ppm", { 41.5, 0.8, 50.3 }, { 50, 2.5, 50 } },
        /* Next to building_b of chunk 2 (x 16-22, z 52-58), looking at its
         * textured walls from 5 m. */
        { "city_building.ppm", { 24, 3, 62 }, { 19, 5, 55 } },
    };
    e_game_data hd = hole_data();
    unsigned k;
    for (k = 0; k < E_ARRAY_COUNT(views); k++) {
        present_log log;
        const e_stats *s;
        /* With the player box at the spawn point, as the game draws it. */
        s = render_view(&g_game_data, views[k].pos, views[k].target, 1, &log);
        E_REQUIRE(s != NULL);
        write_ppm(views[k].name);
        print_stats(views[k].name, s);
        E_CHECK_EQ_INT(log.calls, E_BAND_COUNT);
        E_CHECK_EQ_INT(log.bad, 0);
        E_CHECK(s->tris_drawn > 0);
        E_CHECK_EQ_INT(s->tris_dropped, 0);
        E_CHECK(s->heap_persistent_used + s->heap_frame_peak + 16384u <= s->heap_capacity);
        E_REQUIRE(render_view(&hd, views[k].pos, views[k].target, 1, &log) != NULL);
        {
            char name[64];
            snprintf(name, sizeof(name), "holes_%s", views[k].name);
            write_ppm(name);
        }
        E_CHECK_EQ_INT(hole_pixels(), 0);
    }
}

E_TEST(dynamic_objects_last_one_frame)
{
    e_engine *e = e_init(&g_game_data);
    present_log log;
    const e_stats *s;
    e_camera *cam;
    uint32_t base;
    int i;
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);
    s = render_once(e, &log);
    base = s->instances_drawn;

    /* The player box right in front of the camera. */
    e_draw_prefab(e, DATA_PLAYER_PREFAB, e_v3(FX(31), 0, FX(24)), 0);
    s = render_once(e, &log);
    E_CHECK_EQ_INT(s->instances_drawn, base + 1);
    s = render_once(e, &log);
    E_CHECK_EQ_INT(s->instances_drawn, base); /* cleared after the frame */

    /* Invalid prefabs and submissions beyond E_MAX_DYNAMIC are ignored. */
    e_draw_prefab(e, 9999, cam->pos, 0);
    for (i = 0; i < E_MAX_DYNAMIC + 5; i++)
        e_draw_prefab(e, DATA_PLAYER_PREFAB, e_v3(FX(31), 0, FX(24 + 0.1 * i)), 0);
    s = render_once(e, &log);
    E_CHECK_EQ_INT(s->instances_drawn, base + E_MAX_DYNAMIC);
}

E_TEST(camera_inside_a_building_and_outside_the_map)
{
    /* Odd placements must not crash or overflow. */
    static const double places[][4] = {
        { 12, 4, 12, 0 },      /* inside building_a */
        { -20, 5, -20, 135 },  /* outside the map, looking at it */
        { 31, 0.3, 24, 90 },   /* at ground level */
        { 31, 60, 24, 0 },     /* very high */
    };
    unsigned k;
    for (k = 0; k < E_ARRAY_COUNT(places); k++) {
        e_engine *e = e_init(&g_game_data);
        present_log log;
        const e_stats *s;
        e_camera *cam;
        E_REQUIRE(e != NULL);
        cam = e_engine_camera(e);
        cam->pos = e_v3(FX(places[k][0]), FX(places[k][1]), FX(places[k][2]));
        cam->yaw = (e_angle)(int)(places[k][3] * 65536 / 360);
        cam->pitch = E_ANGLE_DEG(-20);
        s = render_once(e, &log);
        E_CHECK_EQ_INT(log.calls, E_BAND_COUNT);
        E_CHECK_EQ_INT(s->tris_dropped, 0);
    }
}

/* Tilted objects (e_draw_prefab_rot): pitch = roll = 0 draws exactly what
 * e_draw_prefab draws; a car on its side and a pitched one draw something
 * else, and a tilted closed box has no hole. */
static void draw_car(e_angle pitch, e_angle roll, int rot)
{
    present_log log;
    e_engine *e = e_init(&g_game_data);
    e_camera *cam = e_engine_camera(e);
    cam->pos = e_v3(FX(29), FX(3), FX(18));
    e_camera_look_at(cam, e_v3(FX(31), FX(1), FX(26)));
    if (rot)
        e_draw_prefab_rot(e, DATA_PREFAB_CAR, e_v3(FX(31), FX(1), FX(26)), 0x2000, pitch, roll);
    else
        e_draw_prefab(e, DATA_PREFAB_CAR, e_v3(FX(31), FX(1), FX(26)), 0x2000);
    (void)render_once(e, &log);
}

E_TEST(tilted_objects)
{
    static e_color upright[E_SCREEN_W * E_SCREEN_H];
    draw_car(0, 0, 0);
    memcpy(upright, g_frame, sizeof(upright));
    draw_car(0, 0, 1);
    E_CHECK(memcmp(upright, g_frame, sizeof(upright)) == 0);
    draw_car(E_ANGLE_QUARTER / 3, 0, 1);
    write_ppm("tilt_pitch.ppm");
    E_CHECK(memcmp(upright, g_frame, sizeof(upright)) != 0);
    draw_car(0, E_ANGLE_QUARTER, 1);
    write_ppm("tilt_roll.ppm");
    E_CHECK(memcmp(upright, g_frame, sizeof(upright)) != 0);
    {
        e_game_data d = hole_data();
        present_log log;
        e_engine *e = e_init(&d);
        e_camera *cam = e_engine_camera(e);
        const e_stats *st;
        cam->pos = e_v3(FX(29), FX(3), FX(18));
        e_camera_look_at(cam, e_v3(FX(31), FX(1), FX(26)));
        /* The player's box is closed (the car has no bottom: tilted, one sees
         * the sky through it). */
        e_draw_prefab_rot(e, DATA_PREFAB_PLAYER, e_v3(FX(30), FX(1), FX(22)), 0x2000,
                          E_ANGLE_QUARTER / 3, E_ANGLE_QUARTER / 2);
        st = render_once(e, &log);
        write_ppm("tilt_holes.ppm");
        E_CHECK_EQ_INT(st->tris_dropped, 0);
        E_CHECK_EQ_INT(hole_pixels(), 0);
    }
}

/* Sloped cells on a copy of the small map: a grass hill whose
 * corners are welded to the flat grass around it (cells x 8-11, z 8-11, up to
 * 2.25 m), and on the textured sidewalk (x 4-7, z 12-13) cells whose shared
 * edges differ, crossing once, so that the sides between them are drawn. The
 * view has no holes, and the hill changes what is drawn. */
static e_cell g_slope_cells[E_CHUNK_CELL_COUNT];
static e_slope g_slopes[32];
static e_chunk g_slope_chunks[4];

static void slope_cell(int x, int z, int nw, int ne, int sw, int se, uint16_t *n)
{
    e_cell *c = &g_slope_cells[z * E_CHUNK_CELLS + x];
    e_slope *s = &g_slopes[*n];
    int top = nw;
    if (ne > top) top = ne;
    if (sw > top) top = sw;
    if (se > top) top = se;
    s->h[E_SLOPE_NW] = (uint8_t)nw;
    s->h[E_SLOPE_NE] = (uint8_t)ne;
    s->h[E_SLOPE_SW] = (uint8_t)sw;
    s->h[E_SLOPE_SE] = (uint8_t)se;
    s->light[0] = 230;
    s->light[1] = 170;
    c->height = (uint8_t)top;
    c->flags = E_CELL_SLOPED;
    c->slope = (uint8_t)(*n)++;
}

static e_game_data slope_data(int with_slopes)
{
    /* Corner heights of the hill on the vertex grid x 8-12, z 8-12. */
    static const int hill[5][5] = {
        { 4, 4, 4, 4, 4 }, { 4, 8, 8, 6, 4 }, { 4, 8, 9, 7, 4 }, { 4, 6, 7, 5, 4 },
        { 4, 4, 4, 4, 4 },
    };
    e_game_data d = hole_data();
    uint16_t n = 0;
    int x, z;
    memcpy(g_slope_cells, g_game_data.chunks[0].cells, sizeof(g_slope_cells));
    if (with_slopes) {
        for (z = 0; z < 4; z++) {
            for (x = 0; x < 4; x++) {
                slope_cell(8 + x, 8 + z, hill[z][x] - 3, hill[z][x + 1] - 3, hill[z + 1][x] - 3,
                           hill[z + 1][x + 1] - 3, &n);
            }
        }
        slope_cell(5, 12, 1, 5, 1, 1, &n);  /* east edge above its flat neighbour */
        slope_cell(5, 13, 1, 1, 1, 5, &n);  /* east edge (1, 5) ... */
        slope_cell(6, 13, 5, 5, 1, 1, &n);  /* ... against west edge (5, 1): they cross */
    }
    memcpy(g_slope_chunks, g_game_data.chunks, sizeof(g_slope_chunks));
    for (x = 0; x < 4; x++) {
        g_slope_chunks[x].pvs = NULL;
        g_slope_chunks[x].npvs = 0;
    }
    g_slope_chunks[0].cells = g_slope_cells;
    g_slope_chunks[0].slopes = n ? g_slopes : NULL;
    g_slope_chunks[0].nslopes = n;
    d.chunks = g_slope_chunks;
    return d;
}

E_TEST(sloped_cells_have_no_holes)
{
    static e_color flat[E_SCREEN_W * E_SCREEN_H];
    static const double views[3][2][3] = {
        { { 30, 4, 34 }, { 18, 1, 20 } },
        { { 4, 3, 30 }, { 14, 1, 24 } },
        { { 20, 6, 4 }, { 18, 1, 18 } },
    };
    present_log log;
    e_game_data flat_d, d;
    const e_stats *s;
    int v, holes, changed, i;
    for (v = 0; v < 3; v++) {
        flat_d = slope_data(0);
        s = render_view(&flat_d, views[v][0], views[v][1], 0, &log);
        E_REQUIRE(s != NULL);
        memcpy(flat, g_frame, sizeof(flat));
        d = slope_data(1);
        s = render_view(&d, views[v][0], views[v][1], 0, &log);
        E_REQUIRE(s != NULL);
        E_CHECK_EQ_INT(s->tris_dropped, 0);
        holes = hole_pixels();
        for (changed = 0, i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) changed += g_frame[i] != flat[i];
        printf("  slopes view %d: %u tris, %d pixels changed, %d holes\n", v, s->tris_drawn,
               changed, holes);
        E_CHECK_EQ_INT(holes, 0);
        E_CHECK(changed > 500);
        if (v == 0) write_ppm("slopes_0.ppm");
        if (v == 1) write_ppm("slopes_1.ppm");
        if (v == 2) write_ppm("slopes_2.ppm");
    }
}

/* The small map tiled into a 4 x 4 chunk map (128 m) and a 32 x 32 one (1 km,
 * 64 times larger): from the same view of the same tile neighbourhood, the
 * engine uses exactly the same RAM and draws exactly the same pixels, so no
 * state grows with the map size or depends on the absolute position. */
static e_chunk g_tiles[32 * 32];
static e_color g_ref_frame[E_SCREEN_W * E_SCREEN_H];

static const e_stats *render_tiled(int side, int tx, int tz, present_log *log)
{
    static e_game_data d;
    e_engine *e;
    e_camera *cam;
    int i;
    d = g_game_data;
    for (i = 0; i < side * side; i++) {
        g_tiles[i] = g_game_data.chunks[((i / side) % 2) * 2 + (i % side) % 2];
        g_tiles[i].pvs = NULL;
        g_tiles[i].npvs = 0;
    }
    d.chunks = g_tiles;
    d.chunks_w = d.chunks_h = (uint16_t)side;
    e = e_init(&d);
    if (e == NULL) return NULL;
    cam = e_engine_camera(e);
    /* Over the crossroads of tile (tx, tz) (64 m per tile), looking north-west. */
    cam->pos = e_v3(FX(tx * 64 + 34), FX(4), FX(tz * 64 + 34));
    e_camera_look_at(cam, e_v3(FX(tx * 64 + 20), FX(1), FX(tz * 64 + 20)));
    return render_once(e, log);
}

E_TEST(ram_does_not_depend_on_the_map_size)
{
    present_log log;
    const e_stats *s;
    uint32_t persistent, peak, tris;
    s = render_tiled(4, 1, 1, &log);
    E_REQUIRE(s != NULL);
    persistent = s->heap_persistent_used;
    peak = s->heap_frame_peak;
    tris = s->tris_drawn;
    memcpy(g_ref_frame, g_frame, sizeof(g_frame));
    printf("  128 m map: heap persistent %u + frame peak %u, %u tris\n", persistent, peak, tris);

    s = render_tiled(32, 13, 9, &log);
    E_REQUIRE(s != NULL);
    printf("  1 km map:  heap persistent %u + frame peak %u, %u tris\n", s->heap_persistent_used,
           s->heap_frame_peak, s->tris_drawn);
    E_CHECK_EQ_INT(s->heap_persistent_used, persistent);
    E_CHECK_EQ_INT(s->heap_frame_peak, peak);
    E_CHECK_EQ_INT(s->tris_drawn, tris);
    E_CHECK(memcmp(g_ref_frame, g_frame, sizeof(g_frame)) == 0);
    /* And the small map itself: the same persistent RAM. */
    s = render_view(&g_game_data, NULL, NULL, 0, &log);
    E_REQUIRE(s != NULL);
    E_CHECK_EQ_INT(s->heap_persistent_used, persistent);
}

/* A door at yaw 0 in front of the camera, with the light of
 * `d`: the frame in g_frame. */
static int render_wall(const e_game_data *d)
{
    present_log log;
    e_engine *e = e_init(d);
    e_camera *cam;
    if (e == NULL) return 0;
    cam = e_engine_camera(e);
    cam->pos = e_v3(FX(34), FX(4), FX(34));
    e_camera_look_at(cam, e_v3(FX(28), FX(2), FX(28)));
    e_draw_prefab(e, DATA_PREFAB_DOOR, e_v3(FX(30), 0, FX(30)), 0);
    return render_once(e, &log) != NULL;
}

E_TEST(relight_follows_the_sun_of_the_scene)
{
    e_game_data d = g_game_data;
    E_REQUIRE(render_wall(&d));
    memcpy(g_ref_frame, g_frame, sizeof g_frame);
    /* The same sun, computed instead of read. */
    d.relight = 1;
    E_REQUIRE(render_wall(&d));
    E_CHECK(memcmp(g_ref_frame, g_frame, sizeof g_frame) == 0);
    /* Night: meshes at yaw 0 follow only when told to. */
    d.ambient = 8;
    d.sun_dir[0] = d.sun_dir[2] = 0;
    d.sun_dir[1] = -E_FX_ONE;
    d.relight = 0;
    E_REQUIRE(render_wall(&d));
    memcpy(g_ref_frame, g_frame, sizeof g_frame);
    d.relight = 1;
    E_REQUIRE(render_wall(&d));
    E_CHECK(memcmp(g_ref_frame, g_frame, sizeof g_frame) != 0);
}
