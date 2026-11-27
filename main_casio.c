/*
 * main_casio.c - Casio Graph 90+E / fx-CG50 front-end (fxSDK + gint).
 *
 * Build: cd platform/casio && fxsdk build-cg (see platform/casio/README.md).
 *
 * Screen. gint drives the whole 396x224 panel through one RGB565 VRAM
 * (gint_vram). The 320x222 engine frame is centred in it, at x 38..357 and
 * y 1..222. present_band() copies each band into place and dupdate() sends the
 * VRAM to the display once per frame, after the last band. The two 38-pixel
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
 */
#include "e_engine.h"
#include "data.h"

#include <gint/display.h>
#include <gint/keyboard.h>
#include <gint/gint.h>
#include <gint/clock.h>

#include <string.h>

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
/* Present: copy one band into the VRAM                                      */
/* ------------------------------------------------------------------------- */

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    uint16_t *dst = gint_vram + (VIEW_Y + y) * DWIDTH + VIEW_X;
    int row;

    (void)user;
    /* TODO(T10): try gint's DMA (dma_memcpy) or render straight into the VRAM
     * if this copy shows up in the profile. */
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
            gint_osmenu();            /* returns if the user re-opens the add-in */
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
        e_render(engine, present_band, NULL);

        overlay_add(&stats, frame_us, e_get_stats(engine), cpu_mhz);
        overlay_draw(&stats);
        dupdate();
    }

    clock_quit();
    return 0;
}
