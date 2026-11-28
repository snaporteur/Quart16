/*
 * test_raster.c - unit tests for the band rasterizer (e_raster).
 *
 * Coverage: the top-left fill rule against an exact reference, shared edges
 * (every pixel of a mesh drawn exactly once), band-by-band rendering
 * pixel-identical to one full-height band, depth ordering, clipping to the
 * band and the screen (with canaries around the buffers), the guard-band
 * clipper, degenerate triangles, texture wrapping and transparency, and the
 * perspective of textured triangles and horizontal planes against a
 * floating-point reference.
 *
 * Set E_RASTER_PPM_DIR=<dir> to also write the rendered images as PPM files.
 */
#include "e_test.h"
#include "e_raster.h"

#include <math.h>

#define W E_SCREEN_W
#define H E_SCREEN_H
#define NPIX (W * H)

/* Full-screen buffers with canary rows above and below. */
#define CANARY_ROWS 4
#define CANARY 0xA5A5u
static e_color g_cbuf[(H + 2 * CANARY_ROWS) * W];
static uint16_t g_dbuf[(H + 2 * CANARY_ROWS) * W];
static e_color *const g_col = g_cbuf + CANARY_ROWS * W;
static uint16_t *const g_dep = g_dbuf + CANARY_ROWS * W;

static e_color g_col2[NPIX];
static uint16_t g_dep2[NPIX];
static int g_count[NPIX];

/* ---- helpers --------------------------------------------------------------------------- */

static uint32_t g_rng = 1;
static uint32_t rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}
static int rnd_range(int lo, int hi) /* [lo, hi] */
{
    return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}

static void canary_fill(void)
{
    int i;
    for (i = 0; i < CANARY_ROWS * W; i++) {
        g_cbuf[i] = CANARY;
        g_dbuf[i] = CANARY;
        g_cbuf[(H + CANARY_ROWS) * W + i] = CANARY;
        g_dbuf[(H + CANARY_ROWS) * W + i] = CANARY;
    }
}
static int canary_ok(void)
{
    int i;
    for (i = 0; i < CANARY_ROWS * W; i++) {
        if (g_cbuf[i] != CANARY || g_dbuf[i] != CANARY) return 0;
        if (g_cbuf[(H + CANARY_ROWS) * W + i] != CANARY) return 0;
        if (g_dbuf[(H + CANARY_ROWS) * W + i] != CANARY) return 0;
    }
    return 1;
}

static e_band band_of(e_color *c, uint16_t *d, int y0, int h)
{
    e_band b;
    b.color = c + (size_t)y0 * W;
    b.depth = d + (size_t)y0 * W;
    b.stride = W;
    b.y0 = y0;
    b.h = h;
    return b;
}

static e_rvert vtx(double x, double y, int invz)
{
    e_rvert v;
    v.x = (int32_t)floor(x * 16.0 + 0.5);
    v.y = (int32_t)floor(y * 16.0 + 0.5);
    v.u = 0;
    v.v = 0;
    v.invz = (uint16_t)invz;
    return v;
}
static e_rvert vtxuv(double x, double y, int invz, double u, double v)
{
    e_rvert r = vtx(x, y, invz);
    r.u = (int32_t)floor(u * 65536.0 + 0.5);
    r.v = (int32_t)floor(v * 65536.0 + 0.5);
    return r;
}

static void write_ppm(const char *name, const e_color *c)
{
    const char *dir = getenv("E_RASTER_PPM_DIR");
    char path[512];
    FILE *f;
    int i;
    if (!dir) return;
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (i = 0; i < NPIX; i++) {
        unsigned char rgb[3];
        rgb[0] = E_COLOR_R8(c[i]);
        rgb[1] = E_COLOR_G8(c[i]);
        rgb[2] = E_COLOR_B8(c[i]);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* An identity LUT (colour = texel index) and a test texture whose index encodes (s, t). */
static e_color g_lut_id[256];
static uint8_t g_tex8x8[64];   /* index = t * 8 + s + 1 (never 0) */
static uint8_t g_tex_key[64];  /* checkerboard of 0 (transparent) and 7 */
static e_texture g_t8, g_tkey;

/* Runs before main(), so every test sees the textures. */
static E_TEST_CONSTRUCTOR void init_textures(void)
{
    int i;
    for (i = 0; i < 256; i++) g_lut_id[i] = (e_color)i;
    for (i = 0; i < 64; i++) {
        g_tex8x8[i] = (uint8_t)(i + 1);
        g_tex_key[i] = (uint8_t)((((i & 7) ^ (i >> 3)) & 1) ? 7 : 0);
    }
    g_t8.texels = g_tex8x8;
    g_t8.log2w = 3;
    g_t8.log2h = 3;
    g_t8.palette = 0;
    g_t8.flags = 0;
    g_tkey = g_t8;
    g_tkey.texels = g_tex_key;
    g_tkey.flags = E_TEX_TRANSPARENT;
}

/* A generic triangle job, for scenes. */
enum { M_FLAT, M_TEX, M_FLOOR };
typedef struct tri {
    int mode;
    e_rvert v[3];
    e_color c;
    const e_texture *tex;
    const e_floor *fl;
} tri;

static void draw(const e_band *b, const tri *t)
{
    switch (t->mode) {
    case M_FLAT: e_raster_tri_flat(b, &t->v[0], &t->v[1], &t->v[2], t->c); break;
    case M_TEX: e_raster_tri_tex(b, &t->v[0], &t->v[1], &t->v[2], t->tex, g_lut_id); break;
    default: e_raster_tri_floor(b, &t->v[0], &t->v[1], &t->v[2], t->fl, t->tex, g_lut_id); break;
    }
}

/* Renders the scene in bands of band_h rows into (c, d). */
static void render(e_color *c, uint16_t *d, const tri *ts, int n, int band_h)
{
    int y0, k;
    for (y0 = 0; y0 < H; y0 += band_h) {
        e_band b = band_of(c, d, y0, y0 + band_h <= H ? band_h : H - y0);
        e_band_clear(&b, 0x1234);
        for (k = 0; k < n; k++) draw(&b, &ts[k]);
    }
}

/* Coverage of one triangle alone, added to g_count (flat mode, full-height band). */
static void add_coverage(const e_rvert *a, const e_rvert *b, const e_rvert *c)
{
    e_band band = band_of(g_col2, g_dep2, 0, H);
    int i;
    e_band_clear(&band, 0);
    e_raster_tri_flat(&band, a, b, c, 1);
    for (i = 0; i < NPIX; i++) g_count[i] += g_dep2[i] != 0;
}

/* Exact point-in-triangle at pixel centres. Returns 1 inside, 0 outside, -1 when the
 * centre is within eps pixels of an edge line (either answer is acceptable there). */
static int ref_inside(const e_rvert *v0, const e_rvert *v1, const e_rvert *v2, int i, int j,
                      double eps)
{
    const e_rvert *p[3];
    int64_t px = 16 * i + 8, py = 16 * j + 8, area;
    int k, pos = 0, neg = 0, near = 0;
    p[0] = v0;
    p[1] = v1;
    p[2] = v2;
    area = (int64_t)(v1->x - v0->x) * (v2->y - v0->y) - (int64_t)(v2->x - v0->x) * (v1->y - v0->y);
    if (area == 0) return 0;
    for (k = 0; k < 3; k++) {
        const e_rvert *a = p[k], *b = p[(k + 1) % 3];
        int64_t ex = b->x - a->x, ey = b->y - a->y;
        int64_t e = ex * (py - a->y) - ey * (px - a->x);
        double len = sqrt((double)ex * ex + (double)ey * ey);
        if (len > 0 && fabs((double)e) / len < eps * 16.0) near = 1;
        if (e > 0) pos++;
        if (e < 0) neg++;
    }
    if (near) return -1;
    return (area > 0 ? neg == 0 : pos == 0) ? 1 : 0;
}

/* ---- tests ----------------------------------------------------------------------------- */

E_TEST(band_clear_fills_colour_and_depth)
{
    e_band b = band_of(g_col, g_dep, 37, 37);
    int i;
    canary_fill();
    memset(g_col, 0, NPIX * sizeof(e_color));
    memset(g_dep, 0xFF, NPIX * sizeof(uint16_t));
    e_band_clear(&b, 0xBEEF);
    for (i = 0; i < NPIX; i++) {
        int in = i >= 37 * W && i < 74 * W;
        if (in && (g_col[i] != 0xBEEF || g_dep[i] != 0)) break;
        if (!in && (g_col[i] != 0 || g_dep[i] != 0xFFFF)) break;
    }
    E_CHECK_EQ_INT(i, NPIX);
    E_CHECK(canary_ok());
}

E_TEST(fill_rule_matches_exact_reference)
{
    int t, bad = 0, ties = 0;
    g_rng = 12345;
    for (t = 0; t < 300; t++) {
        e_rvert v[3];
        e_band b = band_of(g_col, g_dep, 0, H);
        int k, i, j;
        for (k = 0; k < 3; k++) {
            v[k].x = rnd_range(-200, 16 * W + 200);
            v[k].y = rnd_range(-200, 16 * H + 200);
            v[k].invz = 100;
            /* Every fourth triangle on exact pixel corners / centres: many ties. */
            if (t % 4 == 0) {
                v[k].x &= ~7;
                v[k].y &= ~7;
            }
        }
        e_band_clear(&b, 0);
        e_raster_tri_flat(&b, &v[0], &v[1], &v[2], 1);
        for (j = 0; j < H; j++)
            for (i = 0; i < W; i++) {
                int r = ref_inside(&v[0], &v[1], &v[2], i, j, 0.002);
                int got = g_dep[j * W + i] != 0;
                if (r < 0) ties += 1;
                else if (r != got) bad++;
            }
    }
    E_CHECK_EQ_INT(bad, 0);
    E_CHECK(ties > 0);
}

E_TEST(pixel_aligned_quad_covers_its_rectangle_once)
{
    /* Two triangles of the quad [10, 50) x [20, 47), both diagonals and both windings. */
    int pass;
    for (pass = 0; pass < 4; pass++) {
        e_rvert a = vtx(10, 20, 9), bq = vtx(50, 20, 9), c = vtx(50, 47, 9), d = vtx(10, 47, 9);
        int i, j, bad = 0;
        memset(g_count, 0, sizeof(g_count));
        if (pass & 1) {
            add_coverage(&a, &bq, &c);
            add_coverage(&a, &c, &d);
        } else {
            add_coverage(&a, &bq, &d);
            add_coverage(&bq, &c, &d);
        }
        if (pass & 2) { /* reversed winding of the first one */
            memset(g_count, 0, sizeof(g_count));
            add_coverage(&c, &bq, &a);
            add_coverage(&d, &c, &a);
        }
        for (j = 0; j < H; j++)
            for (i = 0; i < W; i++) {
                int want = i >= 10 && i < 50 && j >= 20 && j < 47;
                if (g_count[j * W + i] != want) bad++;
            }
        E_CHECK_EQ_INT(bad, 0);
    }
}

/* A jittered grid of vertices beyond the screen, triangulated with random diagonals and
 * windings: every screen pixel must be drawn exactly once. */
E_TEST(shared_edges_cover_every_pixel_exactly_once)
{
    enum { NX = 13, NY = 10 };
    static e_rvert g[NY][NX];
    int seed;
    for (seed = 1; seed <= 6; seed++) {
        int x, y, i, bad = 0;
        g_rng = (uint32_t)seed * 7919u;
        for (y = 0; y < NY; y++)
            for (x = 0; x < NX; x++) {
                int jit = (x > 0 && x < NX - 1 && y > 0 && y < NY - 1) ? 150 : 0;
                g[y][x].x = (-40 + x * 34) * 16 + rnd_range(-jit, jit);
                g[y][x].y = (-30 + y * 30) * 16 + rnd_range(-jit, jit);
                /* Snap some to exact pixel centres and corners to create ties. */
                if (rnd() % 3 == 0) {
                    g[y][x].x &= ~7;
                    g[y][x].y &= ~7;
                }
                g[y][x].invz = 50;
            }
        memset(g_count, 0, sizeof(g_count));
        for (y = 0; y + 1 < NY; y++)
            for (x = 0; x + 1 < NX; x++) {
                const e_rvert *a = &g[y][x], *b = &g[y][x + 1], *c = &g[y + 1][x + 1],
                              *d = &g[y + 1][x];
                if (rnd() & 1) {
                    if (rnd() & 1) add_coverage(a, b, c); else add_coverage(c, b, a);
                    if (rnd() & 1) add_coverage(a, c, d); else add_coverage(d, a, c);
                } else {
                    if (rnd() & 1) add_coverage(a, b, d); else add_coverage(b, d, a);
                    if (rnd() & 1) add_coverage(b, c, d); else add_coverage(d, c, b);
                }
            }
        for (i = 0; i < NPIX; i++) bad += g_count[i] != 1;
        E_CHECK_EQ_INT(bad, 0);
    }
}

/* A fan of thin triangles around one centre (many long, nearly parallel shared edges). */
E_TEST(fan_covers_disc_exactly_once)
{
    enum { N = 97 };
    int k, i, over = 0, inside_missing = 0;
    e_rvert c = vtx(160.3, 111.7, 10), p[N];
    for (k = 0; k < N; k++) {
        double a = 2.0 * 3.14159265358979 * k / N;
        p[k] = vtx(160.3 + 150.0 * cos(a), 111.7 + 150.0 * sin(a), 10);
    }
    memset(g_count, 0, sizeof(g_count));
    for (k = 0; k < N; k++) add_coverage(&c, &p[k], &p[(k + 1) % N]);
    for (i = 0; i < NPIX; i++) {
        double dx = (i % W) + 0.5 - 160.3, dy = (i / W) + 0.5 - 111.7;
        over += g_count[i] > 1;
        if (dx * dx + dy * dy < 140.0 * 140.0 && g_count[i] != 1) inside_missing++;
    }
    E_CHECK_EQ_INT(over, 0);
    E_CHECK_EQ_INT(inside_missing, 0);
}

static e_floor g_floor_a, g_floor_b;

static void make_floor_cam(e_floor_cam *cam, double cx, double cy, double cz, double yaw,
                           double pitch, double focal, int invz_k)
{
    double f[3], u[3], r[3];
    int k;
    f[0] = sin(yaw) * cos(pitch);
    f[1] = -sin(pitch);
    f[2] = cos(yaw) * cos(pitch);
    u[0] = sin(yaw) * sin(pitch);
    u[1] = cos(pitch);
    u[2] = cos(yaw) * sin(pitch);
    /* right = fwd x up (right-handed world, y up) */
    r[0] = f[1] * u[2] - f[2] * u[1];
    r[1] = 0;
    r[2] = f[0] * u[1] - f[1] * u[0];
    for (k = 0; k < 3; k++) {
        cam->fwd[k] = (e_fx)floor(f[k] * 65536.0 + 0.5);
        cam->up[k] = (e_fx)floor(u[k] * 65536.0 + 0.5);
        cam->right[k] = (e_fx)floor(r[k] * 65536.0 + 0.5);
    }
    cam->pos[0] = (e_fx)floor(cx * 65536.0 + 0.5);
    cam->pos[1] = (e_fx)floor(cy * 65536.0 + 0.5);
    cam->pos[2] = (e_fx)floor(cz * 65536.0 + 0.5);
    cam->focal = (e_fx)floor(focal * 65536.0 + 0.5);
    cam->cx = E_FX(W / 2);
    cam->cy = E_FX(H / 2);
    cam->invz_k = invz_k;
}

static void random_scene(tri *ts, int n)
{
    int k, m;
    for (k = 0; k < n; k++) {
        tri *t = &ts[k];
        int big = rnd() % 10 == 0;
        t->mode = (int)(rnd() % 3);
        t->c = (e_color)rnd();
        t->tex = (rnd() & 1) ? &g_t8 : &g_tkey;
        t->fl = (rnd() & 1) ? &g_floor_a : &g_floor_b;
        for (m = 0; m < 3; m++) {
            if (big) {
                t->v[m].x = rnd_range(-60000, 60000) * 16;
                t->v[m].y = rnd_range(-60000, 60000) * 16;
            } else {
                t->v[m].x = rnd_range(-80 * 16, (W + 80) * 16);
                t->v[m].y = rnd_range(-80 * 16, (H + 80) * 16);
            }
            t->v[m].invz = (uint16_t)rnd_range(1, 65535);
            t->v[m].u = (int32_t)(rnd() % (64u << 16)) - (32 << 16);
            t->v[m].v = (int32_t)(rnd() % (64u << 16)) - (32 << 16);
        }
    }
}

E_TEST(bands_are_identical_to_one_full_band)
{
    static tri ts[64];
    static const int heights[] = { E_BAND_H, 1, 7, 50 };
    e_floor_cam cam;
    int seed, hb;
    make_floor_cam(&cam, 3.3, 1.7, -2.1, 0.7, 0.35, 200.0, 16383);
    e_raster_floor_setup(&g_floor_a, &cam, 0, E_FX(32), 0, 0);
    make_floor_cam(&cam, -1.0, 1.5, 4.0, -2.0, -0.2, 150.0, 16383);
    e_raster_floor_setup(&g_floor_b, &cam, E_FX(4), E_FX(16), E_FX(3), 0);
    for (seed = 1; seed <= 60; seed++) {
        g_rng = (uint32_t)seed * 2654435761u;
        random_scene(ts, (int)E_ARRAY_COUNT(ts));
        render(g_col2, g_dep2, ts, (int)E_ARRAY_COUNT(ts), H);
        for (hb = 0; hb < (int)E_ARRAY_COUNT(heights); hb++) {
            canary_fill();
            render(g_col, g_dep, ts, (int)E_ARRAY_COUNT(ts), heights[hb]);
            E_CHECK(memcmp(g_col, g_col2, sizeof(g_col2)) == 0);
            E_CHECK(memcmp(g_dep, g_dep2, sizeof(g_dep2)) == 0);
            E_CHECK(canary_ok());
        }
        if (seed == 1) write_ppm("random_scene", g_col2);
    }
}

/* Prepared triangles (T10): clipped to the guard band once, set up once, then
 * drawn band by band into a colour buffer with a row stride wider than the
 * screen. Same colour and depth as e_raster_tri_* in one full band, and the
 * columns past E_SCREEN_W in each row are never touched. */
#define WIDE_W (W + 24)
static e_color g_wide[H * WIDE_W];

typedef struct prepped {
    int n;                               /* fan pieces */
    e_rtri_tex p[E_RASTER_CLIP_MAX - 2]; /* t only, unless M_TEX */
} prepped;

static void prep_tri(prepped *pp, const tri *t)
{
    e_rvert poly[E_RASTER_CLIP_MAX], tmp[3];
    int n = 3, k;
    const e_rvert *v = t->v;
    if (!e_raster_in_guard(&v[0], &v[1], &v[2])) {
        n = e_raster_clip_guard(&v[0], &v[1], &v[2], poly);
        v = poly;
    } else {
        tmp[0] = v[0];
        tmp[1] = v[1];
        tmp[2] = v[2];
        v = tmp;
    }
    pp->n = 0;
    for (k = 1; k + 1 < n; k++) {
        e_rtri_tex *p = &pp->p[pp->n++];
        if (t->mode == M_TEX)
            e_raster_prep_tex(p, &v[0], &v[k], &v[k + 1]);
        else
            e_raster_prep(&p->t, &v[0], &v[k], &v[k + 1],
                          t->mode == M_FLAT ? E_RPREP_FLAT : E_RPREP_EDGES);
    }
}

static void draw_prepped(const e_band *b, const tri *t, const prepped *pp)
{
    int k;
    for (k = 0; k < pp->n; k++) {
        switch (t->mode) {
        case M_FLAT: e_raster_draw_flat(b, &pp->p[k].t, t->c); break;
        case M_TEX: e_raster_draw_tex(b, &pp->p[k], t->tex, g_lut_id); break;
        default: e_raster_draw_floor(b, &pp->p[k].t, t->fl, t->tex, g_lut_id); break;
        }
    }
}

E_TEST(prepared_triangles_match_per_band_calls)
{
    static tri ts[64];
    static prepped pp[64];
    static const int heights[] = { E_BAND_H, 1, 7, 50, H };
    e_floor_cam cam;
    int seed, hb, k, y, x, bad = 0, margin = 0, clipped = 0;
    make_floor_cam(&cam, 3.3, 1.7, -2.1, 0.7, 0.35, 200.0, 16383);
    e_raster_floor_setup(&g_floor_a, &cam, 0, E_FX(32), 0, 0);
    make_floor_cam(&cam, -1.0, 1.5, 4.0, -2.0, -0.2, 150.0, 16383);
    e_raster_floor_setup(&g_floor_b, &cam, E_FX(4), E_FX(16), E_FX(3), 0);
    for (seed = 1; seed <= 60; seed++) {
        g_rng = (uint32_t)seed * 2246822519u;
        random_scene(ts, (int)E_ARRAY_COUNT(ts));
        render(g_col2, g_dep2, ts, (int)E_ARRAY_COUNT(ts), H);
        for (k = 0; k < (int)E_ARRAY_COUNT(ts); k++) {
            prep_tri(&pp[k], &ts[k]);
            clipped += !e_raster_in_guard(&ts[k].v[0], &ts[k].v[1], &ts[k].v[2]);
        }
        for (hb = 0; hb < (int)E_ARRAY_COUNT(heights); hb++) {
            int y0;
            for (x = 0; x < H * WIDE_W; x++) g_wide[x] = CANARY;
            for (y0 = 0; y0 < H; y0 += heights[hb]) {
                e_band b;
                b.y0 = y0;
                b.h = y0 + heights[hb] <= H ? heights[hb] : H - y0;
                b.color = g_wide + (size_t)y0 * WIDE_W;
                b.depth = g_dep + (size_t)y0 * W;
                b.stride = WIDE_W;
                e_band_clear(&b, 0x1234);
                for (k = 0; k < (int)E_ARRAY_COUNT(ts); k++) draw_prepped(&b, &ts[k], &pp[k]);
            }
            for (y = 0; y < H; y++) {
                bad += memcmp(g_wide + (size_t)y * WIDE_W, g_col2 + (size_t)y * W,
                              W * sizeof(e_color)) != 0;
                for (x = W; x < WIDE_W; x++) margin += g_wide[y * WIDE_W + x] != CANARY;
            }
            E_CHECK(memcmp(g_dep, g_dep2, sizeof(g_dep2)) == 0);
        }
    }
    E_CHECK_EQ_INT(bad, 0);
    E_CHECK_EQ_INT(margin, 0);
    E_CHECK(clipped > 100);
}

/* invz interpolated linearly in screen space at (px, py), in pixels. */
static double ref_invz(const e_rvert *v0, const e_rvert *v1, const e_rvert *v2, double px,
                       double py)
{
    double x0 = v0->x / 16.0, y0 = v0->y / 16.0, x1 = v1->x / 16.0, y1 = v1->y / 16.0;
    double x2 = v2->x / 16.0, y2 = v2->y / 16.0;
    double den = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    double l1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / den;
    double l2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / den;
    return (1.0 - l1 - l2) * v0->invz + l1 * v1->invz + l2 * v2->invz;
}

E_TEST(depth_test_keeps_the_closest)
{
    e_band b = band_of(g_col, g_dep, 0, H);
    e_rvert n0 = vtx(20, 20, 3000), n1 = vtx(200, 30, 3000), n2 = vtx(60, 180, 3000);
    e_rvert f0 = vtx(10, 10, 1000), f1 = vtx(250, 40, 1000), f2 = vtx(80, 200, 1000);
    /* A sloped triangle crossing the near one: closer at its left, farther at its right. */
    e_rvert s0 = vtx(0, 100, 5000), s1 = vtx(200, 90, 100), s2 = vtx(10, 120, 5000);
    int order;
    for (order = 0; order < 2; order++) {
        int i, bad = 0, near_px = 0, cross_s = 0, cross_n = 0;
        e_band_clear(&b, 0);
        if (order == 0) {
            e_raster_tri_flat(&b, &n0, &n1, &n2, 1);
            e_raster_tri_flat(&b, &f0, &f1, &f2, 2);
        } else {
            e_raster_tri_flat(&b, &f0, &f1, &f2, 2);
            e_raster_tri_flat(&b, &n0, &n1, &n2, 1);
        }
        e_raster_tri_flat(&b, &s0, &s1, &s2, 3);
        for (i = 0; i < NPIX; i++) {
            int x = i % W, y = i / W;
            int in_n = ref_inside(&n0, &n1, &n2, x, y, 0.01) == 1;
            int rs = ref_inside(&s0, &s1, &s2, x, y, 0.01);
            if (in_n && rs == 0) {
                near_px++;
                bad += g_col[i] != 1 || g_dep[i] != 3000;
            }
            if (in_n && rs == 1) {
                /* invz of the sloped triangle at the pixel centre (float plane). */
                double zs = ref_invz(&s0, &s1, &s2, x + 0.5, y + 0.5);
                if (zs > 3002.0) {
                    cross_s++;
                    bad += g_col[i] != 3;
                } else if (zs < 2998.0) {
                    cross_n++;
                    bad += g_col[i] != 1;
                }
            }
        }
        E_CHECK(near_px > 1000);
        E_CHECK_EQ_INT(bad, 0);
        E_CHECK(cross_s > 100);
        E_CHECK(cross_n > 100);
    }
}

E_TEST(depth_is_interpolated_linearly)
{
    e_band b = band_of(g_col, g_dep, 0, H);
    e_rvert a = vtx(0, 0, 100), c = vtx(320, 0, 60000), d = vtx(0, 222, 100);
    e_rvert e2 = vtx(320, 222, 60000);
    int x, y, maxerr = 0;
    e_band_clear(&b, 0);
    e_raster_tri_flat(&b, &a, &c, &d, 1);
    e_raster_tri_flat(&b, &c, &e2, &d, 1);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            double want = 100.0 + (60000.0 - 100.0) * (x + 0.5) / 320.0;
            int err = abs((int)g_dep[y * W + x] - (int)floor(want));
            if (err > maxerr) maxerr = err;
        }
    E_CHECK(maxerr <= 1);
}

E_TEST(clipping_off_band_and_off_screen)
{
    e_band b = band_of(g_col, g_dep, 74, 37);
    struct { double x0, y0, x1, y1, x2, y2; } cases[] = {
        { 10, 0, 100, 10, 50, 73.5 },        /* above the band (row 73 centre is 73.5) */
        { 10, 111.5, 100, 130, 50, 200 },    /* below: starts at row 111's centre */
        { -50, 80, -0.5, 90, -20, 100 },     /* left of the screen */
        { 319.5, 80, 400, 90, 330, 100 },    /* right of the screen */
        { -1e5, -1e5, 1e5, -1e5, 0, -500 },  /* huge, above everything */
    };
    int k, i;
    canary_fill();
    for (k = 0; k < (int)E_ARRAY_COUNT(cases); k++) {
        e_rvert v0 = vtx(cases[k].x0, cases[k].y0, 500), v1 = vtx(cases[k].x1, cases[k].y1, 500);
        e_rvert v2 = vtx(cases[k].x2, cases[k].y2, 500);
        int writes = 0;
        memset(g_col, 0, NPIX * sizeof(e_color));
        memset(g_dep, 0, NPIX * sizeof(uint16_t));
        e_raster_tri_flat(&b, &v0, &v1, &v2, 0xFFFF);
        e_raster_tri_tex(&b, &v0, &v1, &v2, &g_t8, g_lut_id);
        e_raster_tri_floor(&b, &v0, &v1, &v2, &g_floor_a, &g_t8, g_lut_id);
        for (i = 0; i < NPIX; i++) writes += g_dep[i] != 0 || g_col[i] != 0;
        E_CHECK_EQ_INT(writes, 0);
    }
    /* Partly inside: only the band rows and the screen columns are written. */
    {
        e_rvert v0 = vtx(-100, -100, 500), v1 = vtx(500, 50, 500), v2 = vtx(100, 400, 500);
        int writes = 0, outside = 0;
        memset(g_col, 0, NPIX * sizeof(e_color));
        memset(g_dep, 0, NPIX * sizeof(uint16_t));
        e_raster_tri_flat(&b, &v0, &v1, &v2, 0xFFFF);
        for (i = 0; i < NPIX; i++) {
            int y = i / W;
            if (g_dep[i]) {
                writes++;
                outside += y < 74 || y >= 111;
            }
        }
        E_CHECK(writes > 37 * 200);
        E_CHECK_EQ_INT(outside, 0);
    }
    /* Spans: off-band rows, x out of the screen, empty ranges. */
    {
        e_span s;
        int writes = 0;
        s.u = s.v = 0;
        s.du = s.dv = 1 << 16;
        s.invz = 77;
        memset(g_dep, 0, NPIX * sizeof(uint16_t));
        e_raster_span_h(&b, 73, 0, W, &s, &g_t8, g_lut_id);
        e_raster_span_h(&b, 111, 0, W, &s, &g_t8, g_lut_id);
        e_raster_span_h(&b, 80, 50, 50, &s, &g_t8, g_lut_id);
        e_raster_span_h(&b, 80, -100, 0, &s, &g_t8, g_lut_id);
        e_raster_span_h(&b, 80, W, W + 100, &s, &g_t8, g_lut_id);
        for (i = 0; i < NPIX; i++) writes += g_dep[i] != 0;
        E_CHECK_EQ_INT(writes, 0);
        e_raster_span_h(&b, 80, -100, W + 100, &s, &g_t8, g_lut_id);
        for (i = 0; i < NPIX; i++) writes += g_dep[i] != 0;
        E_CHECK_EQ_INT(writes, W);
        /* Clipped at x < 0, the texture coordinates are advanced: pixel 0 is texel 100. */
        E_CHECK_EQ_INT(g_col[80 * W + 0], 1 + (100 & 7) + 8 * (100 & 7));
    }
    E_CHECK(canary_ok());
}

E_TEST(degenerate_triangles_draw_nothing)
{
    e_band b = band_of(g_col, g_dep, 0, H);
    e_rvert a = vtx(10, 10, 100), c = vtx(100, 100, 100), mid = vtx(55, 55, 100);
    e_rvert flat0 = vtx(10, 50.5, 100), flat1 = vtx(200, 50.5, 100), flat2 = vtx(300, 50.5, 100);
    int i, writes = 0;
    e_band_clear(&b, 0);
    e_raster_tri_flat(&b, &a, &c, &mid, 1);          /* collinear */
    e_raster_tri_flat(&b, &a, &a, &c, 1);            /* repeated vertex */
    e_raster_tri_flat(&b, &a, &a, &a, 1);            /* a point */
    e_raster_tri_flat(&b, &flat0, &flat1, &flat2, 1); /* horizontal line on centres */
    e_raster_tri_tex(&b, &a, &c, &mid, &g_t8, g_lut_id);
    e_raster_tri_floor(&b, &a, &c, &mid, &g_floor_a, &g_t8, g_lut_id);
    for (i = 0; i < NPIX; i++) writes += g_dep[i] != 0;
    E_CHECK_EQ_INT(writes, 0);
    /* Slivers must not crash nor write far away from themselves. */
    {
        e_rvert s0 = vtx(10, 10, 65535), s1 = vtx(300, 10.05, 1), s2 = vtx(300.01, 10.1, 30000);
        int far = 0;
        e_raster_tri_flat(&b, &s0, &s1, &s2, 1);
        e_raster_tri_tex(&b, &s0, &s1, &s2, &g_t8, g_lut_id);
        for (i = 0; i < NPIX; i++) far += g_dep[i] != 0 && (i / W < 9 || i / W > 11);
        E_CHECK_EQ_INT(far, 0);
    }
}

E_TEST(texture_wraps_in_both_directions)
{
    /* Screen-aligned rectangle with constant depth: u = x - 40 + 0.5 - 13 (one texel per
     * pixel, negative values included), v = (y - 30) / 2 + 3. */
    e_band b = band_of(g_col, g_dep, 0, H);
    double u0 = -13.0, v0 = 3.0;
    e_rvert a = vtxuv(40, 30, 500, u0, v0), c = vtxuv(240, 30, 500, u0 + 200, v0);
    e_rvert d = vtxuv(40, 130, 500, u0, v0 + 50), e2 = vtxuv(240, 130, 500, u0 + 200, v0 + 50);
    int x, y, bad = 0, n = 0;
    e_band_clear(&b, 0);
    e_raster_tri_tex(&b, &a, &c, &d, &g_t8, g_lut_id);
    e_raster_tri_tex(&b, &c, &e2, &d, &g_t8, g_lut_id);
    for (y = 30; y < 130; y++)
        for (x = 40; x < 240; x++) {
            double uf = u0 + (x + 0.5 - 40), vf = v0 + (y + 0.5 - 30) * 0.5;
            int s = (int)floor(uf) & 7, t = (int)floor(vf) & 7;
            n++;
            bad += g_col[y * W + x] != (e_color)(t * 8 + s + 1);
        }
    E_CHECK_EQ_INT(n, 200 * 100);
    E_CHECK_EQ_INT(bad, 0);
}

E_TEST(transparent_texels_are_skipped)
{
    e_band b = band_of(g_col, g_dep, 0, H);
    e_rvert a = vtxuv(0, 0, 500, 0, 0), c = vtxuv(64, 0, 500, 64, 0);
    e_rvert d = vtxuv(0, 64, 500, 0, 64), e2 = vtxuv(64, 64, 500, 64, 64);
    e_span s;
    int x, y, bad = 0;
    e_band_clear(&b, 0xF00D);
    e_raster_tri_tex(&b, &a, &c, &d, &g_tkey, g_lut_id);
    e_raster_tri_tex(&b, &c, &e2, &d, &g_tkey, g_lut_id);
    s.u = 0;
    s.v = 0;
    s.du = 1 << 16;
    s.dv = 0;
    s.invz = 500;
    e_raster_span_h(&b, 100, 0, 64, &s, &g_tkey, g_lut_id);
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            int opaque = ((x ^ y) & 1) != 0;
            bad += opaque ? (g_col[y * W + x] != 7 || g_dep[y * W + x] != 500)
                          : (g_col[y * W + x] != 0xF00D || g_dep[y * W + x] != 0);
        }
    for (x = 0; x < 64; x++) {
        int opaque = (x & 1) != 0;
        bad += opaque ? g_col[100 * W + x] != 7 : g_col[100 * W + x] != 0xF00D;
    }
    E_CHECK_EQ_INT(bad, 0);
}

/* Perspective-correct reference: u = sum(l_i u_i w_i) / sum(l_i w_i), with screen-space
 * barycentric coordinates l_i at the pixel centre. */
static void ref_uv(const e_rvert *v, double px, double py, double *u, double *vv)
{
    double x0 = v[0].x / 16.0, y0 = v[0].y / 16.0, x1 = v[1].x / 16.0, y1 = v[1].y / 16.0;
    double x2 = v[2].x / 16.0, y2 = v[2].y / 16.0;
    double den = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    double l1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / den;
    double l2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / den;
    double l0 = 1.0 - l1 - l2;
    double w0 = v[0].invz, w1 = v[1].invz, w2 = v[2].invz, ws = l0 * w0 + l1 * w1 + l2 * w2;
    *u = (l0 * w0 * v[0].u + l1 * w1 * v[1].u + l2 * w2 * v[2].u) / ws / 65536.0;
    *vv = (l0 * w0 * v[0].v + l1 * w1 * v[1].v + l2 * w2 * v[2].v) / ws / 65536.0;
}

/*
 * Compares a textured triangle with the reference. With subdiv = 0 the reference is exact
 * perspective at every pixel. With subdiv = 1 it is the documented approximation: exact at
 * the first pixel of each row and then every 16 pixels (and one past the last pixel), affine
 * in between, which is what e_raster_tri_tex promises. Use subdiv = 1 when the depth varies
 * a lot along rows (the error of the affine pieces is inherent there), 0 when the triangle
 * may have been split by the guard-band clipper (its rows then start elsewhere).
 */
static void check_tex_tri_vs_reference(const e_rvert *v, double tol_texels, int subdiv,
                                       int *n_out, int *bad_out)
{
    e_band b = band_of(g_col, g_dep, 0, H);
    int x, y, n = 0, bad = 0;
    e_band_clear(&b, 0);
    e_raster_tri_tex(&b, &v[0], &v[1], &v[2], &g_t8, g_lut_id);
    for (y = 0; y < H; y++) {
        int rx0 = 0, rx1 = 0;
        while (rx0 < W && !g_dep[y * W + rx0]) rx0++;
        for (x = rx0; x < W; x++)
            if (g_dep[y * W + x]) rx1 = x + 1;
        for (x = 0; x < W; x++) {
            double uf, vf, fu, fv;
            int got = g_col[y * W + x], s, t, ok = 0, ds, dt;
            if (!g_dep[y * W + x]) continue;
            if (subdiv) {
                int xa = rx0 + ((x - rx0) & ~15), xb = xa + 16 < rx1 ? xa + 16 : rx1;
                double ua, va, ub, vb, f = (double)(x - xa) / (xb - xa);
                ref_uv(v, xa + 0.5, y + 0.5, &ua, &va);
                ref_uv(v, xb + 0.5, y + 0.5, &ub, &vb);
                uf = ua + (ub - ua) * f;
                vf = va + (vb - va) * f;
            } else {
                ref_uv(v, x + 0.5, y + 0.5, &uf, &vf);
            }
            n++;
            s = (got - 1) & 7;
            t = ((got - 1) >> 3) & 7;
            /* Accept texel s if the reference lies within tol of it (modulo 8). */
            for (ds = -1; ds <= 1 && !ok; ds++)
                for (dt = -1; dt <= 1 && !ok; dt++) {
                    double cu = floor(uf + ds * tol_texels), cv = floor(vf + dt * tol_texels);
                    fu = fmod(fmod(cu, 8.0) + 8.0, 8.0);
                    fv = fmod(fmod(cv, 8.0) + 8.0, 8.0);
                    ok = (int)fu == s && (int)fv == t;
                }
            bad += !ok;
        }
    }
    *n_out = n;
    *bad_out = bad;
}

E_TEST(textured_triangle_perspective_matches_reference)
{
    /* A floor-like quad receding to the top of the screen: depth ratio 20 between its near
     * and far edges, 64 texels across. */
    e_rvert q[4], t[3];
    int n, bad;
    q[0] = vtxuv(-60, 221, 20000, 0, 0);
    q[1] = vtxuv(380, 221, 20000, 64, 0);
    q[2] = vtxuv(170, 20, 1000, 64, 64);
    q[3] = vtxuv(150, 20, 1000, 0, 64);
    t[0] = q[0];
    t[1] = q[1];
    t[2] = q[2];
    check_tex_tri_vs_reference(t, 0.12, 1, &n, &bad);
    E_CHECK(n > 10000);
    E_CHECK_EQ_INT(bad, 0);
    write_ppm("tex_perspective", g_col);
    t[0] = q[0];
    t[1] = q[2];
    t[2] = q[3];
    check_tex_tri_vs_reference(t, 0.12, 1, &n, &bad);
    E_CHECK(n > 1000);
    E_CHECK_EQ_INT(bad, 0);
    /* A wall seen at a grazing angle, texture tiled 40 times, negative coordinates. */
    t[0] = vtxuv(5, 10, 60000, -300.5, -7);
    t[1] = vtxuv(315, 100, 900, 20.25, -7);
    t[2] = vtxuv(5, 215, 60000, -300.5, 33);
    check_tex_tri_vs_reference(t, 0.12, 1, &n, &bad);
    E_CHECK(n > 10000);
    E_CHECK_EQ_INT(bad, 0);
    /* A huge triangle through the guard-band clipper keeps the perspective right. */
    t[0] = vtxuv(-20000, 300, 400, -3000, 0);
    t[1] = vtxuv(20000, 300, 400, 3000, 0);
    t[2] = vtxuv(160, -5000, 40, 0, 900);
    check_tex_tri_vs_reference(t, 0.05, 0, &n, &bad);
    E_CHECK(n > 40000);
    E_CHECK_EQ_INT(bad, 0);
}

E_TEST(huge_triangles_through_the_guard_band_are_watertight)
{
    /* Two triangles sharing a diagonal, with vertices far outside the guard band. */
    e_rvert a = vtx(-90000, -70000, 100), b = vtx(80000, -50000, 100);
    e_rvert c = vtx(95000, 80000, 100), d = vtx(-85000, 60000, 100);
    int i, bad = 0;
    memset(g_count, 0, sizeof(g_count));
    add_coverage(&a, &b, &c);
    add_coverage(&a, &c, &d);
    for (i = 0; i < NPIX; i++) bad += g_count[i] != 1;
    E_CHECK_EQ_INT(bad, 0);
    /* Diagonal crossing the screen: both halves are present. */
    {
        e_rvert e1 = vtx(-50000, -50000, 100), e2 = vtx(50000, 50000, 100);
        e_rvert e3 = vtx(50000, -50000, 100), e4 = vtx(-50000, 50000, 100);
        memset(g_count, 0, sizeof(g_count));
        add_coverage(&e1, &e2, &e3);
        add_coverage(&e2, &e1, &e4);
        bad = 0;
        for (i = 0; i < NPIX; i++) bad += g_count[i] != 1;
        E_CHECK_EQ_INT(bad, 0);
    }
}

/* Floating-point reference of a horizontal plane. */
typedef struct ref_cam {
    double pos[3], r[3], u[3], f[3], focal, cx, cy, k;
} ref_cam;

static void ref_cam_from(ref_cam *rc, const e_floor_cam *c)
{
    int k;
    for (k = 0; k < 3; k++) {
        rc->pos[k] = c->pos[k] / 65536.0;
        rc->r[k] = c->right[k] / 65536.0;
        rc->u[k] = c->up[k] / 65536.0;
        rc->f[k] = c->fwd[k] / 65536.0;
    }
    rc->focal = c->focal / 65536.0;
    rc->cx = c->cx / 65536.0;
    rc->cy = c->cy / 65536.0;
    rc->k = c->invz_k;
}

/* Returns 0 when the ray does not hit the plane in front of the camera. */
static int ref_floor(const ref_cam *c, double plane_y, double tpu, double uoff, double voff,
                     double px, double py, double *u, double *v, double *z)
{
    double a = (px - c->cx) / c->focal, b = (py - c->cy) / c->focal, d[3];
    int k;
    for (k = 0; k < 3; k++) d[k] = c->f[k] + a * c->r[k] - b * c->u[k];
    if (d[1] == 0) return 0;
    *z = (plane_y - c->pos[1]) / d[1];
    if (*z <= 0) return 0;
    *u = (c->pos[0] + *z * d[0]) * tpu + uoff;
    *v = (c->pos[2] + *z * d[2]) * tpu + voff;
    return 1;
}

static double wrap_diff(double a, uint32_t fx) /* a - fx/65536, modulo 65536 texels */
{
    double d = fmod(a - fx / 65536.0, 65536.0);
    if (d > 32768.0) d -= 65536.0;
    if (d < -32768.0) d += 65536.0;
    return d;
}

E_TEST(floor_rows_match_reference)
{
    static const double cams[][6] = {
        /* x, y, z, yaw, pitch, plane_y */
        { 3.3, 1.7, -2.1, 0.7, 0.35, 0.0 },
        { -12.0, 6.0, 40.0, -2.5, 0.6, 0.5 },
        { 100.25, 2.0, -300.0, 3.0, 0.05, 0.0 },
        { 0.0, 1.0, 0.0, 1.2, -0.3, 4.0 }, /* a ceiling above the camera */
    };
    int c;
    for (c = 0; c < (int)E_ARRAY_COUNT(cams); c++) {
        e_floor_cam cam;
        e_floor fl;
        ref_cam rc;
        double tpu = 32.0, plane = cams[c][5], maxu = 0, maxdu = 0, maxz = 0;
        int y, rows = 0;
        make_floor_cam(&cam, cams[c][0], cams[c][1], cams[c][2], cams[c][3], cams[c][4],
                       200.0, 16383);
        ref_cam_from(&rc, &cam);
        e_raster_floor_setup(&fl, &cam, (e_fx)floor(plane * 65536.0 + 0.5), E_FX(32),
                             E_FX(5), E_FX_HALF);
        for (y = 0; y < H; y++) {
            int xs[3] = { 0, 160, 319 }, k;
            for (k = 0; k < 3; k++) {
                e_span s;
                double u, v, z, u1, v1, z1;
                int hit = ref_floor(&rc, plane, tpu, 5.0, 0.5, xs[k] + 0.5, y + 0.5, &u, &v, &z);
                int got = e_raster_floor_row(&fl, y, xs[k], &s);
                if (!hit || z > 60.0 || z < 0.3) continue; /* far rows are fogged out */
                E_REQUIRE(got);
                rows++;
                ref_floor(&rc, plane, tpu, 5.0, 0.5, xs[k] + 1.5, y + 0.5, &u1, &v1, &z1);
                maxu = fmax(maxu, fabs(wrap_diff(u, s.u)) / (1.0 + z));
                maxu = fmax(maxu, fabs(wrap_diff(v, s.v)) / (1.0 + z));
                maxdu = fmax(maxdu, fabs((u1 - u) - s.du / 65536.0));
                maxdu = fmax(maxdu, fabs((v1 - v) - s.dv / 65536.0));
                maxz = fmax(maxz, fabs(s.invz - fmin(65535.0, rc.k / z)) / (1.0 + rc.k / z));
            }
        }
        E_CHECK(rows > 100);
        /* u, v within ~0.01 texel per unit of depth, steps within 1e-3 texel/px, invz
         * within 0.5% (+1). */
        E_CHECK(maxu < 0.01);
        E_CHECK(maxdu < 1e-3);
        E_CHECK(maxz < 0.005);
    }
}

E_TEST(floor_triangle_matches_reference)
{
    e_floor_cam cam;
    e_floor fl;
    ref_cam rc;
    e_band b = band_of(g_col, g_dep, 0, H);
    e_rvert v0 = vtx(-10, 230, 0), v1 = vtx(330, 230, 0), v2 = vtx(160, 40, 0);
    int x, y, n = 0, bad = 0;
    make_floor_cam(&cam, 3.3, 1.7, -2.1, 0.7, 0.35, 200.0, 16383);
    ref_cam_from(&rc, &cam);
    e_raster_floor_setup(&fl, &cam, 0, E_FX(4), 0, 0);
    e_band_clear(&b, 0);
    e_raster_tri_floor(&b, &v0, &v1, &v2, &fl, &g_t8, g_lut_id);
    write_ppm("floor", g_col);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            double u, v, z;
            int got = g_col[y * W + x], s, t, ok = 0, du, dv;
            if (!g_dep[y * W + x]) continue;
            if (!ref_floor(&rc, 0.0, 4.0, 0, 0, x + 0.5, y + 0.5, &u, &v, &z)) {
                bad++;
                continue;
            }
            n++;
            s = (got - 1) & 7;
            t = ((got - 1) >> 3) & 7;
            for (du = -1; du <= 1 && !ok; du++)
                for (dv = -1; dv <= 1 && !ok; dv++)
                    ok = (((int)floor(u + du * 0.01) & 7) == s) &&
                         (((int)floor(v + dv * 0.01) & 7) == t);
            bad += !ok;
            /* Constant depth per row, equal to K / Z. */
            if (fabs(g_dep[y * W + x] - rc.k / z) > 1.0 + 0.002 * rc.k / z) bad++;
        }
    E_CHECK(n > 15000);
    E_CHECK_EQ_INT(bad, 0);
}

E_TEST(floor_and_walls_share_depth)
{
    /* A wall standing on the floor, projected with the same convention: at the contact
     * row the floor's invz equals the wall's invz (within rounding). */
    e_floor_cam cam;
    e_floor fl;
    ref_cam rc;
    double P[3] = { 0.0, 0.0, 6.0 }, d[3], X = 0, Y = 0, Z = 0, sx, sy;
    int k;
    e_span s;
    make_floor_cam(&cam, 0.4, 1.6, 0.0, 0.1, 0.25, 180.0, 16383);
    ref_cam_from(&rc, &cam);
    e_raster_floor_setup(&fl, &cam, 0, E_FX(8), 0, 0);
    for (k = 0; k < 3; k++) {
        d[k] = P[k] - rc.pos[k];
    }
    for (k = 0; k < 3; k++) {
        X += d[k] * rc.r[k];
        Y += d[k] * rc.u[k];
        Z += d[k] * rc.f[k];
    }
    sx = rc.cx + rc.focal * X / Z;
    sy = rc.cy - rc.focal * Y / Z;
    E_REQUIRE(e_raster_floor_row(&fl, (int)floor(sy), (int)floor(sx), &s));
    /* Within one pixel row of the contact point. */
    E_CHECK(fabs(s.invz - rc.k / Z) < 0.02 * rc.k / Z);
}
