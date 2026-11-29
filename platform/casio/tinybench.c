/* tinybench.c - the Casio benchmark add-in (see tinybench.h). */
#include "tinybench.h"
#include "casio_platform.h"

#include "data.h"
#include "e_raster.h"
#include "g_cutscene.h"

#include <gint/keyboard.h>
#include <gint/gint.h>
#include <gint/clock.h>
#include <gint/defs/attributes.h>
#include <gint/bfile.h>

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* Frame benchmark                                                           */
/* ------------------------------------------------------------------------- */

/* The fixed input script: buttons held for a number of 1/24 s frames. It
 * starts at the spawn point (a road with traffic) and covers standing, walking,
 * turning, running and orbiting the camera. */
static const struct { uint32_t held; int frames; } bench_script[] = {
    { 0, 48 },                          /* stand, look down the street */
    { E_BTN_UP, 72 },                   /* walk */
    { E_BTN_LEFT, 24 },                 /* turn */
    { E_BTN_UP | E_BTN_A, 72 },         /* run */
    { E_BTN_R, 48 },                    /* orbit the camera */
    { E_BTN_RIGHT, 24 },                /* turn back */
    { E_BTN_UP | E_BTN_A, 48 },         /* run */
};

typedef struct {
    uint32_t mhz;
    uint32_t frames;
    uint32_t wall_us, wall_max_us;      /* whole frame, dupdate included */
    uint32_t dupdate_us;
    uint32_t stage_us[E_STAGE_COUNT];
    e_raster_prof r;
    uint32_t tris_max;
    uint32_t seg_us[8];                 /* wall time per script segment */
} bench_result;

/* The report is built in RAM and written in one BFile_Write: through fopen,
 * the second 1 KB buffer flush crashed the calculator (seen on the Graph 90+E,
 * fxSDK 2.11 / gint 2.11). */
static char bench_text[4096];
static int bench_len;

static void bout(const char *fmt, ...)
{
    va_list ap;
    int n;
    if (bench_len >= (int)sizeof(bench_text) - 1) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(bench_text + bench_len, sizeof(bench_text) - (size_t)bench_len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        bench_len += n;
        if (bench_len > (int)sizeof(bench_text) - 1) {
            bench_len = (int)sizeof(bench_text) - 1;
        }
    }
}

/* Writes bench_text to \\fls0\TEBENCH.txt. Runs in the OS world
 * (gint_world_switch). Returns 0 on success. */
static int bench_save(void)
{
    static const uint16_t path[] = { '\\', '\\', 'f', 'l', 's', '0', '\\', 'T', 'E', 'B', 'E',
                                     'N', 'C', 'H', '.', 't', 'x', 't', 0 };
    int size, fd, rc;
    if (bench_len & 1) {
        bench_text[bench_len++] = '\n';   /* BFile_Write wants an even size */
    }
    size = bench_len;
    BFile_Remove(path);
    if (BFile_Create(path, BFile_File, &size) < 0) {
        return -1;
    }
    fd = BFile_Open(path, BFile_WriteOnly);
    if (fd < 0) {
        return -2;
    }
    rc = BFile_Write(fd, bench_text, bench_len);
    BFile_Close(fd);
    return rc < 0 ? -3 : 0;
}

static void bench_pass(int speed, bench_result *res)
{
    static const char *const title[2] = { "TinyBench: default clock", "TinyBench: F5 clock" };
    e_engine *engine;
    uint32_t prev = 0;
    size_t s;
    int f, k;

    casio_set_speed(speed);
    memset(res, 0, sizeof(*res));
    res->mhz = casio_cpu_mhz();
    g_cutscene_set_intro(0);         /* measure the game, not the intro */
    engine = e_init(&g_game_data);   /* the same start state for both passes */
    if (engine == NULL) {
        return;
    }
    dclear(C_BLACK);
    dtext(2, 2, C_WHITE, title[speed == CLOCK_SPEED_F5]);
    for (s = 0; s < sizeof(bench_script) / sizeof(bench_script[0]); ++s) {
        for (f = 0; f < bench_script[s].frames; ++f) {
            const e_stats *st;
            e_input in;
            uint32_t t0, t1, t2;

            in.held = bench_script[s].held;
            in.pressed = in.held & ~prev;
            prev = in.held;
            memset(&e_raster_profile, 0, sizeof(e_raster_profile));

            t0 = e_platform_time_us();
            e_update(engine, &in, E_FX_FRAC(1, 24));
            e_render_to(engine, casio_band_target, casio_present_band, NULL);
            t1 = e_platform_time_us();
            dupdate();
            t2 = e_platform_time_us();

            st = e_get_stats(engine);
            res->frames++;
            res->wall_us += t2 - t0;
            if (s < 8) {
                res->seg_us[s] += t2 - t0;
            }
            if (t2 - t0 > res->wall_max_us) {
                res->wall_max_us = t2 - t0;
            }
            res->dupdate_us += t2 - t1;
            for (k = 0; k < E_STAGE_COUNT; ++k) {
                res->stage_us[k] += st->stage_us[k];
            }
            res->r.clear_us += e_raster_profile.clear_us;
            res->r.setup_us += e_raster_profile.setup_us;
            res->r.flat_us += e_raster_profile.flat_us;
            res->r.tex_us += e_raster_profile.tex_us;
            res->r.floor_us += e_raster_profile.floor_us;
            res->r.clip_us += e_raster_profile.clip_us;
            res->r.flat_px += e_raster_profile.flat_px;
            res->r.tex_px += e_raster_profile.tex_px;
            res->r.floor_px += e_raster_profile.floor_px;
            res->r.tris += e_raster_profile.tris;
            res->r.clips += e_raster_profile.clips;
            if (st->tris_drawn > res->tris_max) {
                res->tris_max = st->tris_drawn;
            }
        }
    }
}

/* Average per frame, in microseconds. */
static uint32_t bench_avg(uint32_t total, const bench_result *r)
{
    return r->frames ? total / r->frames : 0u;
}

static void bench_write(const bench_result *r)
{
    static const char *const stage[E_STAGE_COUNT] = { "update", "cull", "transform",
                                                      "raster", "present" };
    int k;
    uint32_t wall = bench_avg(r->wall_us, r);

    bout("clock %lu MHz, %lu frames\n", (unsigned long)r->mhz, (unsigned long)r->frames);
    bout("  fps %lu.%lu  frame %lu us (max %lu)  dupdate %lu us\n",
            (unsigned long)(wall ? 10000000u / wall / 10u : 0u),
            (unsigned long)(wall ? 10000000u / wall % 10u : 0u), (unsigned long)wall,
            (unsigned long)r->wall_max_us, (unsigned long)bench_avg(r->dupdate_us, r));
    for (k = 0; k < E_STAGE_COUNT; ++k) {
        bout("  %-9s %6lu us\n", stage[k], (unsigned long)bench_avg(r->stage_us[k], r));
    }
    bout("  raster detail: clear %lu, setup %lu, clip %lu, flat %lu, tex %lu, floor %lu us\n",
            (unsigned long)bench_avg(r->r.clear_us, r), (unsigned long)bench_avg(r->r.setup_us, r),
            (unsigned long)bench_avg(r->r.clip_us, r), (unsigned long)bench_avg(r->r.flat_us, r),
            (unsigned long)bench_avg(r->r.tex_us, r), (unsigned long)bench_avg(r->r.floor_us, r));
    {
        static const char *const seg[] = { "stand", "walk", "turn", "run", "orbit", "turn back",
                                           "run" };
        size_t i;
        bout("  fps per segment:");
        for (i = 0; i < sizeof(bench_script) / sizeof(bench_script[0]) && i < 8; ++i) {
            uint32_t us = r->seg_us[i] / (uint32_t)bench_script[i].frames;
            bout(" %s %lu.%lu;", seg[i], (unsigned long)(us ? 10000000u / us / 10u : 0u),
                    (unsigned long)(us ? 10000000u / us % 10u : 0u));
        }
        bout("\n");
    }
    bout("  pixels/frame: flat %lu, tex %lu, floor %lu; tri setups %lu; guard clips %lu; "
         "tris max %lu\n",
            (unsigned long)bench_avg(r->r.flat_px, r), (unsigned long)bench_avg(r->r.tex_px, r),
            (unsigned long)bench_avg(r->r.floor_px, r), (unsigned long)bench_avg(r->r.tris, r),
            (unsigned long)bench_avg(r->r.clips, r), (unsigned long)r->tris_max);
}

/* Memory and CPU micro-benchmarks: is the frame bound by the CPU or by the
 * RAM? 16 KB in the add-in's main RAM (.bss) against 8 KB of on-chip XRAM,
 * and a register-only loop that only the CPU clock can speed up. */
static uint32_t bench_ram[4096];               /* 16 KB, .bss (main RAM) */
static uint32_t bench_xram[2048] GXRAM;         /* 8 KB, on-chip XRAM */

typedef struct {
    uint32_t mhz;
    uint32_t ram_write_us, ram_read_us;        /* per 16 KB */
    uint32_t xram_write_us, xram_read_us;      /* per 16 KB (2 x 8 KB) */
    uint32_t alu_us;                           /* 1 000 000 register iterations */
    uint32_t sink;
} bench_mem_result;

static void bench_mem(int speed, bench_mem_result *m)
{
    enum { REPS = 64 };
    volatile uint32_t *ram = bench_ram, *xr = bench_xram;
    uint32_t t, acc = 0, x = 12345u;
    int r, i;

    casio_set_speed(speed);
    m->mhz = casio_cpu_mhz();

    t = e_platform_time_us();
    for (r = 0; r < REPS; ++r) for (i = 0; i < 4096; ++i) ram[i] = (uint32_t)i;
    m->ram_write_us = (e_platform_time_us() - t) / REPS;
    t = e_platform_time_us();
    for (r = 0; r < REPS; ++r) for (i = 0; i < 4096; ++i) acc += ram[i];
    m->ram_read_us = (e_platform_time_us() - t) / REPS;

    t = e_platform_time_us();
    for (r = 0; r < 2 * REPS; ++r) for (i = 0; i < 2048; ++i) xr[i] = (uint32_t)i;
    m->xram_write_us = (e_platform_time_us() - t) / REPS;
    t = e_platform_time_us();
    for (r = 0; r < 2 * REPS; ++r) for (i = 0; i < 2048; ++i) acc += xr[i];
    m->xram_read_us = (e_platform_time_us() - t) / REPS;

    t = e_platform_time_us();
    for (i = 0; i < 1000000; ++i) x = x * 1103515245u + 12345u;
    m->alu_us = e_platform_time_us() - t;
    m->sink = acc + x;
}

static void bench_mem_write(const bench_mem_result *m)
{
    bout("memory @ %lu MHz: RAM 16 KB write %lu us, read %lu us; XRAM 16 KB write %lu us, "
                "read %lu us; ALU 1M iterations %lu us (sink %lu)\n",
            (unsigned long)m->mhz, (unsigned long)m->ram_write_us, (unsigned long)m->ram_read_us,
            (unsigned long)m->xram_write_us, (unsigned long)m->xram_read_us,
            (unsigned long)m->alu_us, (unsigned long)(m->sink & 1u));
}

int tinybench_run(void)
{
    static bench_mem_result mem[2];
    static bench_result res[2];
    int saved = clock_get_speed();
    int ok;

    bench_mem(CLOCK_SPEED_DEFAULT, &mem[0]);
    bench_mem(CLOCK_SPEED_F5, &mem[1]);
    bench_pass(CLOCK_SPEED_DEFAULT, &res[0]);
    bench_pass(CLOCK_SPEED_F5, &res[1]);
    casio_set_speed(saved);

    bench_len = 0;
    bout("tinyengine TinyBench, fixed 1/24 s step, %u script frames\n",
         (unsigned)(res[0].frames));
    bench_mem_write(&mem[0]);
    bench_mem_write(&mem[1]);
    bench_write(&res[0]);
    bench_write(&res[1]);
    ok = gint_world_switch(GINT_CALL(bench_save)) == 0;
    casio_show_message("TinyBench done",
                       ok ? "Results in TEBENCH.txt" : "Could not write TEBENCH.txt",
                       "Plug in over USB to read them.", "Press any key to quit.");
    getkey();
    casio_clock_quit();
    return 0;
}
