/*
 * main_numworks.c - NumWorks front-end (external app, EADK).
 *
 * Built by CMake (see platform/numworks/README.md): the preset numworks for the
 * app, numworks-emu for the N0120 emulator (platform/numworks/emu), and
 * numworks-host for a UBSan build on this computer (platform/numworks/sim).
 *
 * Screen. The display is 320x240 and the top 18 rows are the status bar, so
 * the 320x222 engine frame goes right below it, at y 18..239. present_band()
 * pushes each band straight to the display as one rectangle: there is no
 * framebuffer in RAM. The status bar area shows the debug overlay instead:
 *   fps, wall time per frame (ms), engine time per frame (ms), and the engine
 *   heap peak / capacity (KB), averaged over the last half second.
 *
 * Keys:
 *   arrows = D-pad    OK = A       Back = B     Shift = X    Alpha = Y
 *   x,n,t = L         var = R      EXE = START  Toolbox = SELECT
 *   Home = quit the app
 *
 * Leaving with Home (device). Epsilon's kernel ends an external app on Home
 * by itself: a keyboard scan that sees Home notes it, and the kernel jumps
 * back to the checkpoint Epsilon set before starting the app, inside
 * eadk_event_get, or from a 500 ms timer for an app that never calls it
 * (Epsilon 18.2 sources, the last with the kernel). Two rules follow, both
 * found on Epsilon 26.4.0, where breaking either crashed the calculator once
 * back in Epsilon:
 *   - never return from main on Home: the Home the kernel noted would be
 *     taken later, in Epsilon itself. The app calls eadk_event_get once a
 *     frame, without waiting, so the kernel ends it at once, between frames;
 *   - give the RAM back clean: Epsilon crashes after an app that leaves its
 *     RAM dirty (what it keeps there is not known). On Home, nw_leave()
 *     clears the app's RAM before the kernel ends it.
 * The N0120 emulator's eadk_event_get ends the app on Home as the kernel
 * does (emu/guest.c); the host build, which has no kernel, quits from the
 * loop.
 *
 * Time. EADK only has a millisecond clock (eadk_timing_millis), so
 * e_platform_time_us() and every timing shown here have a 1 ms resolution.
 * Cycles = microseconds * 550 on an N0120 (Cortex-M7, 550 MHz at most).
 */
#include "e_engine.h"
#include "data.h"
#include "frontend.h"
#include "nw_storage.h"
#include "save_text.h"
#include "e_memory.h"

#include <eadk.h>
#include <string.h>

/* App metadata read by the NumWorks launcher (the icon comes from
 * platform/numworks/icon.png, converted by nwlink into eadk_app_icon). The
 * sections only exist on the device (nwlink's linker script places them); the
 * EADK emulator (platform/numworks/sim) builds this file for the host, whose
 * object format has no such sections. */
#if defined(PLATFORM_DEVICE) && PLATFORM_DEVICE
#  define EADK_SECTION(name) __attribute__((section(name)))
#else
#  define EADK_SECTION(name)
#endif
/* E_GAME_NAME: the "name" of the game's project file, defined by the build. */
#ifndef E_GAME_NAME
#  define E_GAME_NAME "tinyengine"
#endif
const char eadk_app_name[] EADK_SECTION(".rodata.eadk_app_name") = E_GAME_NAME;
const uint32_t eadk_api_level EADK_SECTION(".rodata.eadk_api_level") = 0;

#define STATUS_BAR_H   18
#define VIEW_Y         STATUS_BAR_H     /* first screen row of the engine frame */

E_STATIC_ASSERT(E_SCREEN_W == EADK_SCREEN_WIDTH, numworks_frame_is_screen_wide);
E_STATIC_ASSERT(VIEW_Y + E_SCREEN_H <= EADK_SCREEN_HEIGHT, numworks_frame_fits_below_bar);

#define OVERLAY_FG       eadk_color_white
#define OVERLAY_BG       eadk_color_black
#define OVERLAY_COLS     44               /* small font: 7 px per char */
#define STATS_WINDOW_US  500000u          /* overlay refresh period */

/* ------------------------------------------------------------------------- */
/* Time                                                                      */
/* ------------------------------------------------------------------------- */

uint32_t e_platform_time_us(void)
{
    /* Wraps at 2^32 us like the hook requires: (a * b) mod 2^32 is what the
     * unsigned differences need. */
    return (uint32_t)eadk_timing_millis() * 1000u;
}

/* ------------------------------------------------------------------------- */
/* Saved game: a Python script of the calculator's storage (nw_storage.h)    */
/* ------------------------------------------------------------------------- */

/* The script is <game>_save.py, the game's name made a name Epsilon takes for a
 * script ([a-z_][a-z0-9_]*: lower case, '-' becomes '_'). Its value is what
 * Epsilon keeps for a script: one status byte (0: not imported by the
 * console), the text of save_text.h, a terminating 0. The text is built in the
 * frame arena, above the blob that e_save_write holds there. */
#define NW_SAVE_SUFFIX "_save.py"
#define NW_SAVE_NAME_MAX 40u
/* Room for a script a little longer than ours (line ends changed by a
 * transfer): beyond it, the read is cut and refused. */
#define NW_SAVE_SLACK 512u

E_STATIC_ASSERT(sizeof(E_GAME_NAME) - 1u + sizeof(NW_SAVE_SUFFIX) + 1u <= NW_SAVE_NAME_MAX,
                numworks_save_name_fits);

static void nw_save_name(char name[NW_SAVE_NAME_MAX])
{
    const char *g = E_GAME_NAME;
    char *p = name;
    if (*g >= '0' && *g <= '9') *p++ = '_';
    for (; *g != '\0'; g++) {
        char c = *g;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        *p++ = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '_';
    }
    memcpy(p, NW_SAVE_SUFFIX, sizeof(NW_SAVE_SUFFIX));
}

int e_platform_save_write(const void *bytes, uint32_t len)
{
    char name[NW_SAVE_NAME_MAX];
    e_arena *arena = e_mem_frame();
    size_t mark = e_arena_mark(arena);
    uint32_t text = fe_save_text_size(E_GAME_NAME, len);
    char *value = (char *)e_arena_alloc(arena, text + 2u);
    int ok = 0;
    if (value != NULL) {
        value[0] = 0;
        fe_save_text_encode(value + 1, E_GAME_NAME, bytes, len);
        value[1u + text] = '\0';
        nw_save_name(name);
        ok = nw_storage_write(name, value, text + 2u);
    }
    e_arena_reset_to(arena, mark);
    return ok;
}

int32_t e_platform_save_read(void *buf, uint32_t max)
{
    char name[NW_SAVE_NAME_MAX];
    e_arena *arena = e_mem_frame();
    size_t mark = e_arena_mark(arena);
    uint32_t cap = fe_save_text_size(E_GAME_NAME, max) + 2u + NW_SAVE_SLACK;
    char *value = (char *)e_arena_alloc(arena, cap);
    int32_t got = -1;
    if (value != NULL) {
        nw_save_name(name);
        got = nw_storage_read(name, value, cap);
        /* The status byte, then the text; a script that is not a save gives no
         * byte, which e_save_read takes for a foreign save. */
        if (got >= 1) {
            got = fe_save_text_decode(value + 1, (uint32_t)got - 1u, E_GAME_NAME, buf, max);
            if (got < 0) got = 0;
        } else {
            got = -1;
        }
    }
    e_arena_reset_to(arena, mark);
    return got;
}

/* ------------------------------------------------------------------------- */
/* Text                                                                      */
/* ------------------------------------------------------------------------- */

static void draw_text(const char *text, int x, int y, bool large, eadk_color_t fg)
{
    eadk_point_t at;

    at.x = (uint16_t)x;
    at.y = (uint16_t)y;
    eadk_display_draw_string(text, at, large, fg, OVERLAY_BG);
}

/* ------------------------------------------------------------------------- */
/* Present: one band = one rectangle pushed to the display                   */
/* ------------------------------------------------------------------------- */

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    eadk_rect_t rect;

    (void)user;
    rect.x = 0;
    rect.y = (uint16_t)(VIEW_Y + y);
    rect.width = E_SCREEN_W;
    rect.height = (uint16_t)h;
    /* e_color and eadk_color_t are both RGB565 in a uint16_t. */
    eadk_display_push_rect(rect, pixels);
}

/* ------------------------------------------------------------------------- */
/* Input                                                                     */
/* ------------------------------------------------------------------------- */

static uint32_t buttons_from(eadk_keyboard_state_t keys)
{
    static const struct { eadk_key_t key; uint32_t button; } map[] = {
        { eadk_key_up, E_BTN_UP },         { eadk_key_down, E_BTN_DOWN },
        { eadk_key_left, E_BTN_LEFT },     { eadk_key_right, E_BTN_RIGHT },
        { eadk_key_ok, E_BTN_A },          { eadk_key_back, E_BTN_B },
        { eadk_key_shift, E_BTN_X },       { eadk_key_alpha, E_BTN_Y },
        { eadk_key_xnt, E_BTN_L },         { eadk_key_var, E_BTN_R },
        { eadk_key_exe, E_BTN_START },     { eadk_key_toolbox, E_BTN_SELECT },
    };
    uint32_t held = 0;
    size_t i;

    for (i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        if (eadk_keyboard_key_down(keys, map[i].key)) {
            held |= map[i].button;
        }
    }
    return held;
}

/* ------------------------------------------------------------------------- */
/* Overlay (in the status bar)                                               */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint32_t wall_us;     /* sums over the current window */
    uint32_t frames;
    uint32_t engine_us;
} overlay;

/* Accumulates one frame; returns 1 and fills `line` when the window is over. */
static int overlay_add(overlay *o, uint32_t frame_us, const e_stats *st,
                       char line[OVERLAY_COLS + 1])
{
    char text[96];   /* longest possible line, cut to OVERLAY_COLS below */
    uint32_t heap_peak_kb;
    char *p;
    int i;

    o->wall_us += frame_us;
    o->frames += 1u;
    o->engine_us += st->frame_us;
    if (o->wall_us < STATS_WINDOW_US) {
        return 0;
    }

    heap_peak_kb = (st->heap_persistent_peak + st->heap_frame_peak + 1023u) / 1024u;

    /* "23.9fps 41.8ms eng 38.1ms heap 121/150K" */
    p = text;
    p = fe_put_tenths(p, (uint32_t)(((uint64_t)o->frames * 10000000u) / o->wall_us));
    p = fe_put_s(p, "fps ");
    p = fe_put_tenths(p, o->wall_us / (o->frames * 100u));
    p = fe_put_s(p, "ms eng ");
    p = fe_put_tenths(p, o->engine_us / (o->frames * 100u));
    p = fe_put_s(p, "ms heap ");
    p = fe_put_u(p, heap_peak_kb);
    *p++ = '/';
    p = fe_put_u(p, st->heap_capacity / 1024u);
    *p++ = 'K';

    /* Pad with spaces so a shorter line erases the end of the previous one. */
    for (i = 0; i < OVERLAY_COLS; ++i) {
        line[i] = (text + i < p) ? text[i] : ' ';
    }
    line[OVERLAY_COLS] = '\0';

    o->wall_us = 0;
    o->frames = 0;
    o->engine_us = 0;
    return 1;
}

static void clear_status_bar(void)
{
    eadk_rect_t bar;

    bar.x = 0;
    bar.y = 0;
    bar.width = EADK_SCREEN_WIDTH;
    bar.height = STATUS_BAR_H;
    eadk_display_push_rect_uniform(bar, OVERLAY_BG);
}

/* ------------------------------------------------------------------------- */
/* Leaving with Home (device; see the top of the file)                       */
/* ------------------------------------------------------------------------- */

#if defined(PLATFORM_DEVICE) && PLATFORM_DEVICE
/* nwlink's linker script (emu/guest.ld defines the same two): the app's RAM,
 * .data + .bss + what is left up to the end of the range Epsilon gives. */
extern uint8_t _data_section_start_ram[];
extern uint8_t _heap_end[];

#define NW_LEAVE_WAIT_MS 1000u

/* Clears the app's RAM, then lets the kernel end the app in eadk_event_get.
 * Nothing of the app is used after the clear, only locals of this function.
 * If the kernel has not ended the app after a second (a firmware that does it
 * otherwise), the caller returns from main. */
static void nw_leave(void)
{
    uintptr_t begin = (uintptr_t)_data_section_start_ram;
    uintptr_t end = (uintptr_t)_heap_end;
    uintptr_t here = (uintptr_t)&begin;
    uint64_t start;

    /* The stack is Epsilon's, outside this range; were it inside (another
     * firmware), the clear stops 256 bytes below this frame. */
    if (here > begin && here < end) {
        end = here > begin + 256u ? here - 256u : begin;
    }
    memset(_data_section_start_ram, 0, (size_t)(end - begin));
    start = eadk_timing_millis();
    while (eadk_timing_millis() - start < NW_LEAVE_WAIT_MS) {
        int32_t no_wait = 0;
        (void)eadk_event_get(&no_wait);
    }
}
#endif

/* ------------------------------------------------------------------------- */
/* Errors                                                                    */
/* ------------------------------------------------------------------------- */

static void show_message(const char *title, const char *line1, const char *line2,
                         const char *footer)
{
    eadk_display_push_rect_uniform(eadk_screen_rect, OVERLAY_BG);
    draw_text(title, 8, 8, true, eadk_color_red);
    if (line1 != NULL) {
        draw_text(line1, 8, 40, false, OVERLAY_FG);
    }
    if (line2 != NULL) {
        draw_text(line2, 8, 60, false, OVERLAY_FG);
    }
    draw_text(footer, 8, 100, false, OVERLAY_FG);
}

void e_assert_fail(const char *expr, const char *file, int line)
{
    char where[64];
    size_t n = 0;
    char *p;

    /* Keep the end of the path, which names the file (45 columns per line). */
    while (file[n] != '\0') {
        ++n;
    }
    if (n > 36u) {
        file += n - 36u;
    }
    p = fe_put_s(where, file);
    *p++ = ':';
    p = fe_put_u(p, (uint32_t)line);
    *p = '\0';

    show_message("Assertion failed", expr, where,
                 "The app is stopped: press Home or reset.");
    for (;;) {
#if defined(PLATFORM_DEVICE) && PLATFORM_DEVICE
        if (eadk_keyboard_key_down(eadk_keyboard_scan(), eadk_key_home)) {
            nw_leave();
        }
#endif
        eadk_timing_msleep(100);
    }
}

/* ------------------------------------------------------------------------- */
/* Main                                                                      */
/* ------------------------------------------------------------------------- */

int main(int argc, char *argv[])
{
    static overlay stats;
    static char line[OVERLAY_COLS + 1];
    e_engine *engine;
    uint32_t prev_held;
    uint32_t t_prev;

    (void)argc;
    (void)argv;

    engine = e_init(&g_game_data);
    if (engine == NULL) {
        char text[48];

        *fe_put_versions(text, (uint32_t)g_game_data.version) = '\0';
        show_message("e_init failed", text, "(or the heap is too small)",
                     "Press Back or Home to quit.");
        for (;;) {
            eadk_keyboard_state_t keys = eadk_keyboard_scan();
            if (eadk_keyboard_key_down(keys, eadk_key_back)) {
                return 1;
            }
#if defined(PLATFORM_DEVICE) && PLATFORM_DEVICE
            if (eadk_keyboard_key_down(keys, eadk_key_home)) {
                nw_leave();
                return 1;
            }
#else
            if (eadk_keyboard_key_down(keys, eadk_key_home)) {
                return 1;
            }
#endif
            eadk_timing_msleep(20);
        }
    }

    clear_status_bar();
    draw_text("tinyengine", 2, 2, false, OVERLAY_FG);
    prev_held = buttons_from(eadk_keyboard_scan());   /* keys held at launch */
    t_prev = e_platform_time_us();

    for (;;) {
        eadk_keyboard_state_t keys = eadk_keyboard_scan();
        e_input input;
        uint32_t t_now;
        uint32_t frame_us;

#if defined(PLATFORM_DEVICE) && PLATFORM_DEVICE
        if (eadk_keyboard_key_down(keys, eadk_key_home)) {
            nw_leave();
            return 0;
        }
        {
            /* Where the kernel takes Home; the event itself is not used. */
            int32_t no_wait = 0;
            (void)eadk_event_get(&no_wait);
        }
#else
        if (eadk_keyboard_key_down(keys, eadk_key_home)) {
            break;
        }
#endif
        input.held = buttons_from(keys);
        input.pressed = input.held & ~prev_held;
        prev_held = input.held;

        t_now = e_platform_time_us();
        frame_us = t_now - t_prev;
        t_prev = t_now;

        /* frame_us is 0 for a frame faster than the 1 ms clock. */
        e_update(engine, &input, fe_frame_dt(frame_us, E_FX_FRAC(1, 60)));
        e_render(engine, present_band, NULL);

        if (overlay_add(&stats, frame_us, e_get_stats(engine), line)) {
            draw_text(line, 2, 2, false, OVERLAY_FG);
        }
    }
    return 0;
}
