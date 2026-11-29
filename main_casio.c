/*
 * main_casio.c - Casio Graph 90+E / fx-CG50 front-end (fxSDK + gint): the game
 * loop, the keys and the debug overlay. platform/casio/casio_platform.c holds
 * the clock, the CPU speed and the screen.
 *
 * Build, from the repository root: fxsdk build-cg, or the casio preset (see
 * platform/casio/README.md). With the CMake option TINYENGINE_BENCH the add-in
 * is the benchmark TinyBench instead (platform/casio/tinybench.h).
 *
 * Screen. The 320x222 engine frame is centred in the 396x224 panel (see
 * casio_platform.h). The two 38-pixel side margins hold the debug overlay, so it
 * never covers the game image:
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
 */
#include "casio_platform.h"
#include "frontend.h"

#include "data.h"
#if defined(CASIO_BENCH)
#  include "tinybench.h"
#endif

#include <gint/keyboard.h>
#include <gint/gint.h>

E_STATIC_ASSERT(E_STAGE_COUNT == 5, casio_overlay_names_every_stage);

/* Overlay layout: one text line every LINE_H pixels in each margin. */
#define LINE_H          12
#define LEFT_TEXT_X     2
#define RIGHT_TEXT_X    (CASIO_VIEW_X + E_SCREEN_W + 2)
#define STATS_WINDOW_US 500000u              /* overlay refresh period */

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

/* Writes v10 / 10 with one decimal ("12.3") and a terminator. */
static char *fmt_tenths(char *buf, uint32_t v10)
{
    *fe_put_tenths(buf, v10) = '\0';
    return buf;
}

/* Draws a dim label and its value under it, then moves *y down. */
static void overlay_pair(int x, int *y, const char *label, const char *value)
{
    dtext(x, *y, CASIO_TEXT_DIM, label);
    dtext(x, *y + LINE_H, CASIO_TEXT_FG, value);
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

    drect(0, 0, CASIO_VIEW_X - 1, DHEIGHT - 1, C_BLACK);
    drect(CASIO_VIEW_X + E_SCREEN_W, 0, DWIDTH - 1, DHEIGHT - 1, C_BLACK);

    y = 2;
    overlay_pair(LEFT_TEXT_X, &y, "fps", fmt_tenths(buf, o->fps10));
    overlay_pair(LEFT_TEXT_X, &y, "ms", fmt_tenths(buf, o->wall_ms10));
    overlay_pair(LEFT_TEXT_X, &y, "eng", fmt_tenths(buf, o->engine_ms10));
    overlay_pair(LEFT_TEXT_X, &y, "Mcy", fmt_tenths(buf, o->engine_mcy10));

    /* Heap: peak on one line, capacity under it. */
    p = fe_put_u(buf, o->heap_peak_kb);
    *p++ = 'K';
    *p = '\0';
    overlay_pair(LEFT_TEXT_X, &y, "heap", buf);
    buf[0] = '/';
    p = fe_put_u(buf + 1, o->heap_cap_kb);
    *p++ = 'K';
    *p = '\0';
    dtext(LEFT_TEXT_X, y - 2, CASIO_TEXT_DIM, buf);

    y = 2;
    for (i = 0; i < E_STAGE_COUNT; ++i) {
        overlay_pair(RIGHT_TEXT_X, &y, stage_names[i], fmt_tenths(buf, o->stage_ms10[i]));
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

    casio_clock_init();
#if defined(CASIO_BENCH)
    return tinybench_run();
#endif
    casio_speed_enter();
    cpu_mhz = casio_cpu_mhz();

    engine = e_init(&g_game_data);
    if (engine == NULL) {
        char line[48];

        *fe_put_versions(line, (uint32_t)g_game_data.version) = '\0';
        casio_show_message("tinyengine: e_init failed", line, "(or the heap is too small)",
                           "Press any key to quit.");
        getkey();
        casio_speed_leave();
        casio_clock_quit();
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
            casio_speed_leave();
            gint_osmenu();            /* returns if the user re-opens the add-in */
            casio_speed_enter();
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

        /* Without a clock, assume the target rate. */
        e_update(engine, &input, fe_frame_dt(frame_us, E_FX_FRAC(1, 24)));
        e_render_to(engine, casio_band_target, casio_present_band, NULL);

        overlay_add(&stats, frame_us, e_get_stats(engine), cpu_mhz);
        overlay_draw(&stats);
        dupdate();
    }

    casio_speed_leave();
    casio_clock_quit();
    return 0;
}
