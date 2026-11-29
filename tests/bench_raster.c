/*
 * bench_raster.c - host micro-benchmark of the band rasterizer (e_raster), in ns per pixel.
 *
 * Not a test: a CMake target of tests/CMakeLists.txt. Build it in a Release build directory
 * (the engine's release flags) and run it:
 *
 *     cmake --build build --target bench_raster && ./build/bench_raster
 *
 * Every mode draws the whole frame band by band (E_BAND_COUNT bands of E_BAND_H rows), as
 * the pipeline does. Two scenes per mode:
 *   - "quad":  two triangles covering the screen: inner-loop cost (long spans);
 *   - "small": 600 random triangles 8 to 40 px wide: setup and per-row costs included.
 * Every pixel passes the depth test (each frame draws closer than the previous one), so the
 * figures are the cost of a written pixel. The floor mode has a constant depth per row, so
 * its depth is reset before each frame and that reset is timed separately and subtracted.
 * ns/px is the time divided by the number of covered pixels. The Casio budget is ~69 SH4
 * cycles per screen pixel for the whole frame; host figures only rank the modes.
 */
#include "e_raster.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W E_SCREEN_W
#define H E_SCREEN_H

static e_color g_col[W * H];
static uint16_t g_dep[W * H];
static uint8_t g_texels[64 * 64];
static e_color g_lut[256];
static e_texture g_tex, g_tex_key;
static e_floor g_floor;

#define NSMALL 600
static e_rvert g_small[NSMALL][3];
static e_rvert g_quad[2][3];

static uint32_t g_rng = 12345;
static uint32_t rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static double now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static e_band band(int k)
{
    e_band b;
    b.y0 = k * E_BAND_H;
    b.h = E_BAND_H;
    b.color = g_col + (size_t)b.y0 * W;
    b.depth = g_dep + (size_t)b.y0 * W;
    b.stride = W;
    return b;
}

enum { MODE_FLAT, MODE_TEX, MODE_TEX_KEY, MODE_FLOOR };
static const char *const g_mode_name[] = { "flat", "textured", "textured+key", "floor" };

static void set_invz(e_rvert (*t)[3], int n, uint16_t z)
{
    int i, k;
    for (i = 0; i < n; i++)
        for (k = 0; k < 3; k++) t[i][k].invz = z;
}

static void draw_frame(int mode, e_rvert (*t)[3], int n)
{
    int k, i;
    for (k = 0; k < E_BAND_COUNT; k++) {
        e_band b = band(k);
        for (i = 0; i < n; i++) {
            switch (mode) {
            case MODE_FLAT: e_raster_tri_flat(&b, &t[i][0], &t[i][1], &t[i][2], 0x1234); break;
            case MODE_TEX:
                e_raster_tri_tex(&b, &t[i][0], &t[i][1], &t[i][2], &g_tex, g_lut);
                break;
            case MODE_TEX_KEY:
                e_raster_tri_tex(&b, &t[i][0], &t[i][1], &t[i][2], &g_tex_key, g_lut);
                break;
            default:
                e_raster_tri_floor(&b, &t[i][0], &t[i][1], &t[i][2], &g_floor, &g_tex, g_lut);
                break;
            }
        }
    }
}

/* Covered pixels of a scene (sum over triangles, overlaps counted once per triangle). */
static long coverage(e_rvert (*t)[3], int n)
{
    long total = 0;
    int i, p;
    for (i = 0; i < n; i++) {
        e_band b;
        memset(g_dep, 0, sizeof(g_dep));
        b.color = g_col;
        b.depth = g_dep;
        b.y0 = 0;
        b.h = H;
        b.stride = W;
        e_raster_tri_flat(&b, &t[i][0], &t[i][1], &t[i][2], 1);
        for (p = 0; p < W * H; p++) total += g_dep[p] != 0;
    }
    return total;
}

static double time_clear(int frames)
{
    double t0 = now_ns();
    int f;
    for (f = 0; f < frames; f++) memset(g_dep, 0, sizeof(g_dep));
    return now_ns() - t0;
}

static void bench(int mode, const char *scene, e_rvert (*t)[3], int n)
{
    long px = coverage(t, n);
    int frames = 0, f;
    double t0, dt = 0;
    memset(g_dep, 0, sizeof(g_dep));
    /* Run for ~0.4 s, in batches of 50 frames. */
    t0 = now_ns();
    while (dt < 4e8 && frames < 60000 - 50) {
        for (f = 0; f < 50; f++) {
            frames++;
            if (mode == MODE_FLOOR)
                memset(g_dep, 0, sizeof(g_dep));
            else
                set_invz(t, n, (uint16_t)frames);
            draw_frame(mode, t, n);
        }
        dt = now_ns() - t0;
    }
    if (mode == MODE_FLOOR) dt -= time_clear(frames);
    printf("%-13s %-6s %8ld px/frame  %7.2f ns/px  %8.1f us/frame\n", g_mode_name[mode], scene,
           px, dt / ((double)frames * (double)px), dt / frames / 1000.0);
}

static void make_floor(void)
{
    /* Camera 1.7 m above the plane y = 0, pitched down 0.35 rad, yaw 0.7 rad. */
    e_floor_cam cam;
    double yaw = 0.7, pitch = 0.35, f[3], u[3], r[3];
    int k;
    f[0] = sin(yaw) * cos(pitch);
    f[1] = -sin(pitch);
    f[2] = cos(yaw) * cos(pitch);
    u[0] = sin(yaw) * sin(pitch);
    u[1] = cos(pitch);
    u[2] = cos(yaw) * sin(pitch);
    r[0] = f[1] * u[2] - f[2] * u[1];
    r[1] = 0;
    r[2] = f[0] * u[1] - f[1] * u[0];
    for (k = 0; k < 3; k++) {
        cam.fwd[k] = (e_fx)lround(f[k] * 65536.0);
        cam.up[k] = (e_fx)lround(u[k] * 65536.0);
        cam.right[k] = (e_fx)lround(r[k] * 65536.0);
    }
    cam.pos[0] = E_FX(3);
    cam.pos[1] = E_FX_FRAC(17, 10);
    cam.pos[2] = E_FX(-2);
    cam.focal = E_FX(200);
    cam.cx = E_FX(W / 2);
    cam.cy = E_FX(H / 2);
    cam.invz_k = 16383;
    e_raster_floor_setup(&g_floor, &cam, 0, E_FX(16), 0, 0);
}

static void set_v(e_rvert *v, int x, int y, int u, int t)
{
    v->x = x;
    v->y = y;
    v->u = u;
    v->v = t;
    v->invz = 1;
}

int main(void)
{
    int i, k, mode;
    for (i = 0; i < 256; i++) g_lut[i] = (e_color)(i * 0x0101u);
    for (i = 0; i < 64 * 64; i++) g_texels[i] = (uint8_t)(rnd() & 0xFF);
    g_tex.texels = g_texels;
    g_tex.log2w = 6;
    g_tex.log2h = 6;
    g_tex.palette = 0;
    g_tex.flags = 0;
    g_tex_key = g_tex;
    g_tex_key.flags = E_TEX_TRANSPARENT;
    make_floor();

    /* Full-screen quad; the texture is repeated about 3 times across (perspective neutral). */
    set_v(&g_quad[0][0], 0, 0, 0, 0);
    set_v(&g_quad[0][1], W * 16, 0, 200 << 16, 0);
    set_v(&g_quad[0][2], 0, H * 16, 0, 140 << 16);
    set_v(&g_quad[1][0], W * 16, 0, 200 << 16, 0);
    set_v(&g_quad[1][1], W * 16, H * 16, 200 << 16, 140 << 16);
    set_v(&g_quad[1][2], 0, H * 16, 0, 140 << 16);
    /* Random small triangles, texture at about one texel per pixel. */
    for (i = 0; i < NSMALL; i++) {
        int cx = (int)(rnd() % (W * 16)), cy = (int)(rnd() % (H * 16));
        int s = 8 * 16 + (int)(rnd() % (32 * 16));
        for (k = 0; k < 3; k++) {
            int dx = (int)(rnd() % (uint32_t)s) - s / 2, dy = (int)(rnd() % (uint32_t)s) - s / 2;
            /* One texel per pixel: x is 28.4, u is 16.16, and both may be negative. */
            set_v(&g_small[i][k], cx + dx, cy + dy, (cx + dx) * 4096, (cy + dy) * 4096);
        }
    }

    printf("e_raster host benchmark (%dx%d, %d bands of %d rows)\n", W, H, E_BAND_COUNT,
           E_BAND_H);
    for (mode = MODE_FLAT; mode <= MODE_FLOOR; mode++) {
        bench(mode, "quad", g_quad, 2);
        bench(mode, "small", g_small, NSMALL);
    }
    {
        int frames = 2000, f;
        double t0 = now_ns();
        for (f = 0; f < frames; f++)
            for (k = 0; k < E_BAND_COUNT; k++) {
                e_band b = band(k);
                e_band_clear(&b, (e_color)f);
            }
        printf("%-13s %-6s %8d px/frame  %7.2f ns/px\n", "band_clear", "screen", W * H,
               (now_ns() - t0) / ((double)frames * W * H));
    }
    return 0;
}
