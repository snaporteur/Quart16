/*
 * e_engine.c - engine entry points (task T0 stub).
 *
 * This version has no 3D pipeline yet: e_render draws an animated test pattern
 * band by band, which is enough to bring up the front-ends (desktop, Casio,
 * NumWorks) and check that bands are assembled correctly.
 *
 * Test pattern, from top to bottom:
 *   - rows   0-110: eight colour bars (white, yellow, cyan, green, magenta,
 *                   red, blue, black) crossed by a white line sweeping right;
 *   - rows 111-221: a gradient scrolling left (red/blue along X, green along Y);
 *   - rows 196-207: one box per E_BTN_* button, in bit order: grey when up,
 *                   white while held, yellow on the frame it was pressed;
 *   - the first row of each band starts with a marker, 8 px per band index
 *     (band 0 has none), to spot misplaced bands.
 *
 * Owners: T0 wrote the stub; T2 moves the engine state into the heap; T7
 * replaces the render part with the real pipeline.
 */
#include "e_engine.h"

#include <string.h>

/* Internal engine state. Later tasks grow it (memory, world, camera...). */
struct e_engine {
    const e_game_data *data;
    e_stats stats;
    e_input input;          /* input of the last e_update */
    e_fx time;              /* seconds since e_init, wraps after 9 hours */
};

/* TODO(T2): allocate the engine state and the band buffer from the engine
 * heap (persistent arena) instead of these static objects. */
static struct e_engine e_engine_state;
static e_color e_band[E_SCREEN_W * E_BAND_H];

/* ------------------------------------------------------------------------- */
/* Lifecycle                                                                 */
/* ------------------------------------------------------------------------- */

e_engine *e_init(const e_game_data *data)
{
    e_engine *e = &e_engine_state;

    if (data == NULL || data->version != E_ASSETS_VERSION) {
        return NULL;
    }

    memset(e, 0, sizeof(*e));
    e->data = data;
    e->stats.heap_capacity = (uint32_t)E_HEAP_SIZE;
    /* TODO(T2): heap_persistent_used / peak once the heap exists. */

    g_init(e);
    return e;
}

void e_update(e_engine *e, const e_input *in, e_fx dt)
{
    uint32_t t0;

    E_ASSERT(e != NULL && in != NULL);
    t0 = e_platform_time_us();

    e->input = *in;
    e->time += dt;
    g_update(e, in, dt);

    e->stats.stage_us[E_STAGE_UPDATE] = e_platform_time_us() - t0;
}

const e_stats *e_get_stats(const e_engine *e)
{
    E_ASSERT(e != NULL);
    return &e->stats;
}

/* ------------------------------------------------------------------------- */
/* Test pattern                                                              */
/* ------------------------------------------------------------------------- */

#define E_PATTERN_SPLIT_Y 111          /* first row of the gradient */
#define E_PATTERN_BOX_Y   196          /* button boxes: rows [196, 208) */
#define E_PATTERN_BOX_H   12
#define E_PATTERN_BOX_X   8            /* first box, then one every 20 px */
#define E_PATTERN_BOX_W   16
#define E_PATTERN_BOX_STEP 20

static const e_color e_pattern_bars[8] = {
    E_RGB(255, 255, 255), E_RGB(255, 255, 0), E_RGB(0, 255, 255),
    E_RGB(0, 255, 0),     E_RGB(255, 0, 255), E_RGB(255, 0, 0),
    E_RGB(0, 0, 255),     E_RGB(0, 0, 0),
};

/* One row of colour bars, with the sweeping line at column `sweep`. */
static void e_pattern_bars_row(e_color *row, int sweep)
{
    int x;
    for (x = 0; x < E_SCREEN_W; ++x) {
        /* 8 bars of 40 px: x / 40 without a division. */
        row[x] = e_pattern_bars[(x * 205) >> 13];
    }
    row[sweep] = E_RGB(255, 255, 255);
    row[(sweep + 1) % E_SCREEN_W] = E_RGB(255, 255, 255);
}

/* One row of the scrolling gradient, `gy` rows below its top. */
static void e_pattern_gradient_row(e_color *row, int gy, uint32_t scroll)
{
    uint32_t g = (uint32_t)gy * 2u;      /* 0..220 */
    int x;
    for (x = 0; x < E_SCREEN_W; ++x) {
        uint32_t u = ((uint32_t)x + scroll) & 0xFFu;
        row[x] = E_RGB(u, g, 255u - u);
    }
}

/* The button boxes on row y (inside the box rows). */
static void e_pattern_buttons_row(e_color *row, const e_input *in)
{
    int b;
    for (b = 0; b < E_BTN_COUNT; ++b) {
        uint32_t bit = 1u << b;
        e_color c = E_RGB(64, 64, 64);
        int x0 = E_PATTERN_BOX_X + b * E_PATTERN_BOX_STEP;
        int x;
        if (in->pressed & bit) {
            c = E_RGB(255, 255, 0);
        } else if (in->held & bit) {
            c = E_RGB(255, 255, 255);
        }
        for (x = x0; x < x0 + E_PATTERN_BOX_W; ++x) {
            row[x] = c;
        }
    }
}

void e_render(e_engine *e, e_present_fn present, void *user)
{
    uint32_t raster_us = 0;
    uint32_t present_us = 0;
    uint32_t frame;
    uint32_t scroll;
    int sweep;
    int band;

    E_ASSERT(e != NULL && present != NULL);
    frame = e->stats.frame;
    sweep = (int)((frame * 2u) % (uint32_t)E_SCREEN_W);
    scroll = frame * 3u;

    for (band = 0; band < E_BAND_COUNT; ++band) {
        int y0 = band * E_BAND_H;
        uint32_t t0 = e_platform_time_us();
        uint32_t t1;
        int r;

        for (r = 0; r < E_BAND_H; ++r) {
            int y = y0 + r;
            e_color *row = e_band + r * E_SCREEN_W;

            if (y < E_PATTERN_SPLIT_Y) {
                e_pattern_bars_row(row, sweep);
            } else {
                e_pattern_gradient_row(row, y - E_PATTERN_SPLIT_Y, scroll);
            }
            if (y >= E_PATTERN_BOX_Y && y < E_PATTERN_BOX_Y + E_PATTERN_BOX_H) {
                e_pattern_buttons_row(row, &e->input);
            }
            if (r == 0) {
                int x;
                for (x = 0; x < band * 8; ++x) {
                    row[x] = (x & 1) ? E_RGB(0, 0, 0) : E_RGB(255, 255, 255);
                }
            }
        }

        t1 = e_platform_time_us();
        present(user, y0, E_BAND_H, e_band);
        raster_us += t1 - t0;
        present_us += e_platform_time_us() - t1;
    }

    e->stats.stage_us[E_STAGE_CULL] = 0;
    e->stats.stage_us[E_STAGE_TRANSFORM] = 0;
    e->stats.stage_us[E_STAGE_RASTER] = raster_us;
    e->stats.stage_us[E_STAGE_PRESENT] = present_us;
    e->stats.frame_us = e->stats.stage_us[E_STAGE_UPDATE] + raster_us + present_us;
    e->stats.tris_submitted = 0;
    e->stats.tris_drawn = 0;
    e->stats.verts_transformed = 0;
    e->stats.instances_drawn = 0;
    e->stats.frame = frame + 1u;
}
