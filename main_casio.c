/*
 * main_casio.c - Casio Graph 90+E / fx-CG50 front-end (fxSDK + gint).
 *
 * Build: cd platform/casio && fxsdk build-cg (see platform/casio/README.md).
 *
 * Screen. gint drives the whole 396x224 panel through one RGB565 VRAM
 * (gint_vram). The 320x222 engine frame is centred in it, at x 38..357 and
 * y 1..222. The engine draws each band straight into its place in the VRAM
 * (e_render_to with band_target(), row stride DWIDTH), so present_band() has
 * nothing to copy; dupdate() sends the VRAM to the display once per frame,
 * after the last band. The two 38-pixel
 * side margins hold the debug overlay, so it never covers the game image:
 *   left:  fps, wall time per frame (ms), engine time per frame (ms),
 *          engine megacycles per frame, engine heap peak / capacity (KB);
 *   right: engine time per stage (ms): update, cull, transform, raster,
 *          present.
 * Every value is an average over the last half second.
 *
 * Keys:
 *   arrows = D-pad    SHIFT = A    ALPHA = B    OPTN = X    VARS = Y
 *   F1 = L            F2 = R       EXE = START  F6 = SELECT
 *   EXIT = quit the add-in
 *   MENU = the OS main menu; opening the add-in again resumes the game
 *
 * Time. e_platform_time_us() is a free-running microsecond counter built on
 * the TMU that gint's profiler runs (<gint/prof.h> in gint after 2.11, or the
 * separate libprof with -DTINYENGINE_LIBPROF=ON). Without either, it falls back
 * to a 1 kHz gint timer, so the times have a 1 ms resolution.
 * Cycles = microseconds * CPU MHz (about 118 MHz without overclock).
 *
 * Overclock (T10). Built with CASIO_OVERCLOCK (the default, CMake option
 * TINYENGINE_OVERCLOCK), the add-in runs the CPU at gint's CLOCK_SPEED_F5
 * (about 1.6x the default clock) while it is in front, and puts the default
 * speed back on EXIT and while the OS menu is open.
 *
 * Benchmark (T10). Built with CASIO_BENCH (CMake option TINYENGINE_BENCH, which
 * also turns on E_PROFILE_RASTER and libprof), the add-in is "TinyBench": it
 * plays a fixed input script at a fixed 1/24 s step, once at the default clock
 * and once at CLOCK_SPEED_F5, shows the frames as it goes, and writes the
 * averages per stage and per raster sub-stage to TEBENCH.txt at the root of the
 * storage memory. Plug the calculator in over USB to read it.
 */
#include "e_engine.h"
#include "data.h"

#include <gint/display.h>
#include <gint/keyboard.h>
#include <gint/gint.h>
#include <gint/clock.h>

#include <string.h>

#if defined(CASIO_BENCH)
#  include "e_raster.h"
#  include "g_cutscene.h"
#  include <gint/defs/attributes.h>
#  include <stdio.h>
#  include <stdarg.h>
#  include <gint/bfile.h>
#endif

#if defined(__has_include)
#  if __has_include(<gint/prof.h>)
#    include <gint/prof.h>
#    define CASIO_CLOCK_PROF 1
#  endif
#endif
#if !defined(CASIO_CLOCK_PROF) && defined(E_CASIO_LIBPROF)
#  include <libprof.h>
#  define CASIO_CLOCK_PROF 1
#endif
#if !defined(CASIO_CLOCK_PROF)
#  include <gint/timer.h>
#  include <gint/defs/call.h>
#endif

/* Top-left corner of the engine frame in the VRAM. */
#define VIEW_X ((DWIDTH - E_SCREEN_W) / 2)   /* 38 */
#define VIEW_Y ((DHEIGHT - E_SCREEN_H) / 2)  /* 1 */

E_STATIC_ASSERT(DWIDTH >= E_SCREEN_W && DHEIGHT >= E_SCREEN_H, casio_frame_fits_vram);
E_STATIC_ASSERT(E_STAGE_COUNT == 5, casio_overlay_names_every_stage);

/* Overlay layout: one text line every LINE_H pixels in each margin. */
#define LINE_H         12
#define LEFT_TEXT_X    2
#define RIGHT_TEXT_X   (VIEW_X + E_SCREEN_W + 2)
#define OVERLAY_FG     C_WHITE
#define OVERLAY_DIM    C_RGB(16, 16, 16)
#define STATS_WINDOW_US 500000u              /* overlay refresh period */

#define MAX_DT_US      100000u               /* clamp dt after a stall */

/* ------------------------------------------------------------------------- */
/* Time                                                                      */
/* ------------------------------------------------------------------------- */

#if defined(CASIO_CLOCK_PROF)

/* The profiler's TMU counts down from 0xffffffff at Pphi/4 and wraps. We
 * accumulate elapsed ticks in 32.32 fixed-point microseconds, so the result
 * wraps cleanly at 2^32 us as e_platform_time_us() requires. The counter must
 * be read at least every 2^32 ticks (about 9 minutes), which the frame loop
 * does. */
static uint64_t clock_us_per_tick_q32;
static uint64_t clock_acc_q32;
static uint32_t clock_last_tcnt;

static int clock_init(void)
{
    prof_t probe;

    if (prof_init() != 0) {
        return 0;
    }
    /* Ask prof_time() for the length of 2^30 ticks: this gives the tick rate
     * at the current clock settings without hard-coding the prescaler. */
    probe = prof_make();
    probe.elapsed = (uint32_t)1 << 30;
    clock_us_per_tick_q32 = (uint64_t)prof_time(probe) << 2;
    clock_last_tcnt = *prof_tcnt;
    return 1;
}

static void clock_quit(void)
{
    prof_quit();
}

uint32_t e_platform_time_us(void)
{
    uint32_t now = *prof_tcnt;
    uint32_t ticks = clock_last_tcnt - now;   /* the counter goes down */

    clock_last_tcnt = now;
    clock_acc_q32 += (uint64_t)ticks * clock_us_per_tick_q32;
    return (uint32_t)(clock_acc_q32 >> 32);
}

#else /* 1 kHz timer fallback */

static volatile int clock_ms;
static int clock_timer = -1;

static int clock_init(void)
{
    clock_timer = timer_configure(TIMER_ANY, 1000, GINT_CALL_INC(&clock_ms));
    if (clock_timer < 0) {
        return 0;
    }
    timer_start(clock_timer);
    return 1;
}

static void clock_quit(void)
{
    if (clock_timer >= 0) {
        timer_stop(clock_timer);
    }
}

uint32_t e_platform_time_us(void)
{
    return (uint32_t)clock_ms * 1000u;
}

#endif

/* Re-reads the timer rate after a CPU clock change (clock_set_speed changes
 * the peripheral clock that the timers count, so the old rate would make every
 * time, the overlay and the game's dt wrong). e_platform_time_us() keeps
 * counting from where it was. */
static void clock_resync(void)
{
    clock_quit();
    clock_init();
}

/* Frame duration -> engine time step, in e_fx seconds. 4295 / 65536 is
 * 65536 / 1e6 to 8 ppm, and MAX_DT_US * 4295 fits in 32 bits. */
static e_fx frame_dt(uint32_t frame_us)
{
    if (frame_us == 0u) {
        return E_FX_FRAC(1, 24);   /* no clock: assume the target rate */
    }
    if (frame_us > MAX_DT_US) {
        frame_us = MAX_DT_US;
    }
    return (e_fx)((frame_us * 4295u) >> 16);
}

/* ------------------------------------------------------------------------- */
/* Text helpers (no printf)                                                  */
/* ------------------------------------------------------------------------- */

/* Writes v in decimal at p and returns the end; no terminator. */
static char *put_u(char *p, uint32_t v)
{
    char digits[10];
    int n = 0;

    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0u);
    while (n > 0) {
        *p++ = digits[--n];
    }
    return p;
}

/* Writes v10 / 10 with one decimal ("12.3") and a terminator. */
static char *fmt_tenths(char *buf, uint32_t v10)
{
    char *p = put_u(buf, v10 / 10u);

    *p++ = '.';
    *p++ = (char)('0' + v10 % 10u);
    *p = '\0';
    return buf;
}

/* ------------------------------------------------------------------------- */
/* Bands: drawn straight into the VRAM                                       */
/* ------------------------------------------------------------------------- */

/* The VRAM rows of the band at engine rows [y, y + h) (e_target_fn). gint_vram
 * is read at every band, not cached: with triple buffering it changes after
 * each dupdate() (off by default since gint 2.8). The engine writes only the
 * 320 x h rectangle, so the overlay in the side margins is never touched. */
static e_color *band_target(void *user, int y, int h, int *stride)
{
    (void)user;
    (void)h;
    *stride = DWIDTH;
    return (e_color *)gint_vram + (VIEW_Y + y) * DWIDTH + VIEW_X;
}

/* The band is already in the VRAM (pixels is band_target's pointer); a band
 * the engine drew into its own buffer (band_target never returns NULL, so
 * only as a safety net) is copied. */
static void present_band(void *user, int y, int h, const e_color *pixels)
{
    uint16_t *dst = gint_vram + (VIEW_Y + y) * DWIDTH + VIEW_X;
    int row;

    (void)user;
    if (pixels == dst) {
        return;
    }
    for (row = 0; row < h; ++row) {
        memcpy(dst, pixels, E_SCREEN_W * sizeof(e_color));
        dst += DWIDTH;
        pixels += E_SCREEN_W;
    }
}

/* ------------------------------------------------------------------------- */
/* Input                                                                     */
/* ------------------------------------------------------------------------- */

/* Call after clearevents(): keydown() then reports the current state. */
static uint32_t read_buttons(void)
{
    static const struct { int key; uint32_t button; } map[] = {
        { KEY_UP, E_BTN_UP },       { KEY_DOWN, E_BTN_DOWN },
        { KEY_LEFT, E_BTN_LEFT },   { KEY_RIGHT, E_BTN_RIGHT },
        { KEY_SHIFT, E_BTN_A },     { KEY_ALPHA, E_BTN_B },
        { KEY_OPTN, E_BTN_X },      { KEY_VARS, E_BTN_Y },
        { KEY_F1, E_BTN_L },        { KEY_F2, E_BTN_R },
        { KEY_EXE, E_BTN_START },   { KEY_F6, E_BTN_SELECT },
    };
    uint32_t held = 0;
    size_t i;

    for (i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        if (keydown(map[i].key)) {
            held |= map[i].button;
        }
    }
    return held;
}

/* ------------------------------------------------------------------------- */
/* Overlay                                                                   */
/* ------------------------------------------------------------------------- */

typedef struct {
    /* Sums over the current window. */
    uint32_t wall_us;
    uint32_t frames;
    uint32_t engine_us;
    uint32_t stage_us[E_STAGE_COUNT];

    /* Values shown, refreshed at the end of each window (tenths). */
    uint32_t fps10;
    uint32_t wall_ms10;
    uint32_t engine_ms10;
    uint32_t engine_mcy10;
    uint32_t stage_ms10[E_STAGE_COUNT];
    uint32_t heap_peak_kb;
    uint32_t heap_cap_kb;
} overlay;

static void overlay_add(overlay *o, uint32_t frame_us, const e_stats *st, uint32_t cpu_mhz)
{
    int i;

    o->wall_us += frame_us;
    o->frames += 1u;
    o->engine_us += st->frame_us;
    for (i = 0; i < E_STAGE_COUNT; ++i) {
        o->stage_us[i] += st->stage_us[i];
    }
    if (o->wall_us < STATS_WINDOW_US) {
        return;
    }

    o->fps10 = (uint32_t)(((uint64_t)o->frames * 10000000u) / o->wall_us);
    o->wall_ms10 = o->wall_us / (o->frames * 100u);
    o->engine_ms10 = o->engine_us / (o->frames * 100u);
    /* us * MHz = cycles; / 1e5 = tenths of megacycles. */
    o->engine_mcy10 = (uint32_t)(((uint64_t)o->engine_us * cpu_mhz) / ((uint64_t)o->frames * 100000u));
    for (i = 0; i < E_STAGE_COUNT; ++i) {
        o->stage_ms10[i] = o->stage_us[i] / (o->frames * 100u);
        o->stage_us[i] = 0;
    }
    o->heap_peak_kb = (st->heap_persistent_peak + st->heap_frame_peak + 1023u) / 1024u;
    o->heap_cap_kb = st->heap_capacity / 1024u;

    o->wall_us = 0;
    o->frames = 0;
    o->engine_us = 0;
}

/* Draws a dim label and its value under it, then moves *y down. */
static void overlay_pair(int x, int *y, const char *label, const char *value)
{
    dtext(x, *y, OVERLAY_DIM, label);
    dtext(x, *y + LINE_H, OVERLAY_FG, value);
    *y += 2 * LINE_H + 2;
}

static void overlay_draw(const overlay *o)
{
    static const char *const stage_names[E_STAGE_COUNT] = {
        "upd", "cull", "xfrm", "rast", "pres"
    };
    char buf[16];
    char *p;
    int y;
    int i;

    drect(0, 0, VIEW_X - 1, DHEIGHT - 1, C_BLACK);
    drect(VIEW_X + E_SCREEN_W, 0, DWIDTH - 1, DHEIGHT - 1, C_BLACK);

    y = 2;
    overlay_pair(LEFT_TEXT_X, &y, "fps", fmt_tenths(buf, o->fps10));
    overlay_pair(LEFT_TEXT_X, &y, "ms", fmt_tenths(buf, o->wall_ms10));
    overlay_pair(LEFT_TEXT_X, &y, "eng", fmt_tenths(buf, o->engine_ms10));
    overlay_pair(LEFT_TEXT_X, &y, "Mcy", fmt_tenths(buf, o->engine_mcy10));

    /* Heap: peak on one line, capacity under it. */
    p = put_u(buf, o->heap_peak_kb);
    *p++ = 'K';
    *p = '\0';
    overlay_pair(LEFT_TEXT_X, &y, "heap", buf);
    buf[0] = '/';
    p = put_u(buf + 1, o->heap_cap_kb);
    *p++ = 'K';
    *p = '\0';
    dtext(LEFT_TEXT_X, y - 2, OVERLAY_DIM, buf);

    y = 2;
    for (i = 0; i < E_STAGE_COUNT; ++i) {
        overlay_pair(RIGHT_TEXT_X, &y, stage_names[i], fmt_tenths(buf, o->stage_ms10[i]));
    }
}

/* ------------------------------------------------------------------------- */
/* Errors                                                                    */
/* ------------------------------------------------------------------------- */

/* Full-screen message. The caller waits with getkey(), which also handles
 * MENU (back to the OS main menu). */
static void show_message(const char *title, const char *line1, const char *line2,
                         const char *footer)
{
    dclear(C_BLACK);
    dtext(8, 8, C_RED, title);
    if (line1 != NULL) {
        dtext(8, 28, C_WHITE, line1);
    }
    if (line2 != NULL) {
        dtext(8, 44, C_WHITE, line2);
    }
    dtext(8, 72, OVERLAY_DIM, footer);
    dupdate();
}

void e_assert_fail(const char *expr, const char *file, int line)
{
    char where[96];
    size_t n = strlen(file);
    char *p;

    /* Keep the end of the path, which names the file. */
    if (n > sizeof(where) - 16u) {
        file += n - (sizeof(where) - 16u);
    }
    p = where;
    while (*file != '\0') {
        *p++ = *file++;
    }
    *p++ = ':';
    p = put_u(p, (uint32_t)line);
    *p = '\0';

    show_message("tinyengine: assertion failed", expr, where, "Press MENU to leave.");
    for (;;) {
        getkey();   /* MENU goes back to the OS; nothing else returns */
    }
}

/* ------------------------------------------------------------------------- */
/* Overclock                                                                 */
/* ------------------------------------------------------------------------- */

static int speed_saved = CLOCK_SPEED_DEFAULT;

/* Puts the CPU at the add-in's speed (CLOCK_SPEED_F5 with CASIO_OVERCLOCK). */
static void speed_enter(void)
{
#if defined(CASIO_OVERCLOCK)
    speed_saved = clock_get_speed();
    if (speed_saved < CLOCK_SPEED_F1 || speed_saved > CLOCK_SPEED_F5) {
        speed_saved = CLOCK_SPEED_DEFAULT;
    }
    clock_set_speed(CLOCK_SPEED_F5);
    clock_resync();
#endif
}

/* Gives the OS its clock speed back (EXIT, OS menu). */
static void speed_leave(void)
{
#if defined(CASIO_OVERCLOCK)
    clock_set_speed(speed_saved);
    clock_resync();
#endif
}

#if defined(CASIO_BENCH)
/* ------------------------------------------------------------------------- */
/* Benchmark (CASIO_BENCH)                                                   */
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

    clock_set_speed(speed);
    clock_resync();
    memset(res, 0, sizeof(*res));
    res->mhz = (uint32_t)clock_freq()->Iphi_f / 1000000u;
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
            e_render_to(engine, band_target, present_band, NULL);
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

    clock_set_speed(speed);
    clock_resync();
    m->mhz = (uint32_t)clock_freq()->Iphi_f / 1000000u;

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

static int bench_main(void)
{
    static bench_mem_result mem[2];
    static bench_result res[2];
    int saved = clock_get_speed();
    int ok;

    bench_mem(CLOCK_SPEED_DEFAULT, &mem[0]);
    bench_mem(CLOCK_SPEED_F5, &mem[1]);
    bench_pass(CLOCK_SPEED_DEFAULT, &res[0]);
    bench_pass(CLOCK_SPEED_F5, &res[1]);
    clock_set_speed(saved);
    clock_resync();

    bench_len = 0;
    bout("tinyengine TinyBench (T10), fixed 1/24 s step, %u script frames\n",
         (unsigned)(res[0].frames));
    bench_mem_write(&mem[0]);
    bench_mem_write(&mem[1]);
    bench_write(&res[0]);
    bench_write(&res[1]);
    ok = gint_world_switch(GINT_CALL(bench_save)) == 0;
    show_message("TinyBench done", ok ? "Results in TEBENCH.txt" : "Could not write TEBENCH.txt",
                 "Plug in over USB to read them.", "Press any key to quit.");
    getkey();
    clock_quit();
    return 0;
}
#endif /* CASIO_BENCH */

/* ------------------------------------------------------------------------- */
/* Main                                                                      */
/* ------------------------------------------------------------------------- */

int main(void)
{
    static overlay stats;   /* static: keeps it off the small stack */
    e_engine *engine;
    uint32_t prev_held;
    uint32_t t_prev;
    uint32_t cpu_mhz;

    clock_init();
#if defined(CASIO_BENCH)
    return bench_main();
#endif
    speed_enter();
    cpu_mhz = (uint32_t)clock_freq()->Iphi_f / 1000000u;

    engine = e_init(&g_game_data);
    if (engine == NULL) {
        char line[48];
        char *p = line;
        const char *s = "data version ";
        while (*s != '\0') {
            *p++ = *s++;
        }
        p = put_u(p, (uint32_t)g_game_data.version);
        s = ", engine ";
        while (*s != '\0') {
            *p++ = *s++;
        }
        p = put_u(p, (uint32_t)E_ASSETS_VERSION);
        *p = '\0';
        show_message("tinyengine: e_init failed", line, "(or the heap is too small)",
                     "Press any key to quit.");
        getkey();
        speed_leave();
        clock_quit();
        return 1;
    }

    dclear(C_BLACK);
    clearevents();
    prev_held = read_buttons();   /* keys held at launch (EXE) are not "pressed" */
    t_prev = e_platform_time_us();

    for (;;) {
        e_input input;
        uint32_t t_now;
        uint32_t frame_us;

        clearevents();
        if (keydown(KEY_EXIT)) {
            break;
        }
        if (keydown(KEY_MENU)) {
            speed_leave();
            gint_osmenu();            /* returns if the user re-opens the add-in */
            speed_enter();
            dclear(C_BLACK);
            clearevents();
            prev_held = read_buttons();
            t_prev = e_platform_time_us();
            continue;
        }

        input.held = read_buttons();
        input.pressed = input.held & ~prev_held;
        prev_held = input.held;

        t_now = e_platform_time_us();
        frame_us = t_now - t_prev;
        t_prev = t_now;

        e_update(engine, &input, frame_dt(frame_us));
        e_render_to(engine, band_target, present_band, NULL);

        overlay_add(&stats, frame_us, e_get_stats(engine), cpu_mhz);
        overlay_draw(&stats);
        dupdate();
    }

    speed_leave();
    clock_quit();
    return 0;
}
