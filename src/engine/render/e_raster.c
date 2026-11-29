/*
 * e_raster.c - the band clears and the immediate entry points e_raster_tri_*,
 * which reject, clip to the guard band, prepare and draw in one call. See
 * e_raster.h for the conventions; the rasterizer's modules are listed in
 * e_raster_internal.h.
 */
#include "e_raster_internal.h"

#include <string.h>

e_raster_prof e_raster_profile;

/* ---- band clear ----------------------------------------------------------------------- */

void e_band_clear(const e_band *b, e_color sky)
{
    size_t n = (size_t)b->h * E_SCREEN_W, cs = (size_t)b->stride;
    e_color *c = b->color;
    int x, r;
    R_PROF_T0(t0);
    if (b->h <= 0) return;
    memset(b->depth, 0, n * sizeof(uint16_t));
    for (x = 0; x < E_SCREEN_W; x++) c[x] = sky;
    for (r = 1; r < b->h; r++) memcpy(c + (size_t)r * cs, c, E_SCREEN_W * sizeof(e_color));
    R_PROF_ADD(clear_us, t0);
}

void e_band_clear_depth(const e_band *b)
{
    R_PROF_T0(t0);
    if (b->h <= 0) return;
    memset(b->depth, 0, (size_t)b->h * E_SCREEN_W * sizeof(uint16_t));
    R_PROF_ADD(clear_us, t0);
}

void e_band_fill_sky(const e_band *b, e_color sky)
{
    const uint16_t *d = b->depth;
    e_color *c = b->color;
    int x, r;
    R_PROF_T0(t0);
    for (r = 0; r < b->h; r++) {
        for (x = 0; x < E_SCREEN_W; x++) {
            if (d[x] == 0) c[x] = sky;
        }
        d += E_SCREEN_W;
        c += b->stride;
    }
    R_PROF_ADD(clear_us, t0);
}

/* ---- immediate mode: prepare and draw in one call -------------------------------------- */

enum { R_FLAT, R_TEX, R_FLOOR };

/* What to draw a triangle with. */
typedef struct r_job {
    int mode;
    e_color color;
    const e_texture *tex;
    const e_color *lut;
    const e_floor *floor;
} r_job;

/* A triangle whose vertices are all within the guard band. */
static void r_tri_core(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                       const e_rvert *v2, const r_job *job)
{
    switch (job->mode) {
    case R_FLAT: {
        e_rtri t;
        if (e_raster_prep(&t, v0, v1, v2, E_RPREP_FLAT)) e_raster_draw_flat(b, &t, job->color);
        break;
    }
    case R_TEX: {
        e_rtri_tex t;
        if (e_raster_prep_tex(&t, v0, v1, v2)) e_raster_draw_tex(b, &t, job->tex, job->lut);
        break;
    }
    default: {
        e_rtri t;
        if (e_raster_prep(&t, v0, v1, v2, E_RPREP_EDGES))
            e_raster_draw_floor(b, &t, job->floor, job->tex, job->lut);
        break;
    }
    }
}

/* Entry point of every triangle mode: trivial rejection, then the guard band. */
static void r_tri(const e_band *b, const e_rvert *v0, const e_rvert *v1, const e_rvert *v2,
                  const r_job *job)
{
    int32_t xmin = e_fxmin(e_fxmin(v0->x, v1->x), v2->x);
    int32_t xmax = e_fxmax(e_fxmax(v0->x, v1->x), v2->x);
    int32_t ymin = e_fxmin(e_fxmin(v0->y, v1->y), v2->y);
    int32_t ymax = e_fxmax(e_fxmax(v0->y, v1->y), v2->y);
    /* Rows covered are within [ceil(ymin - 0.5), ceil(ymax - 0.5)), same for columns. */
    if (e_raster_first_px(ymax) <= b->y0 || e_raster_first_px(ymin) >= b->y0 + b->h) return;
    if (e_raster_first_px(xmax) <= 0 || e_raster_first_px(xmin) >= E_SCREEN_W) return;
    if (xmin >= -R_GUARD && xmax <= R_GUARD && ymin >= -R_GUARD && ymax <= R_GUARD) {
        r_tri_core(b, v0, v1, v2, job);
    } else {
        e_rvert p[E_RASTER_CLIP_MAX];
        int n = e_raster_clip_guard(v0, v1, v2, p), k;
        for (k = 1; k + 1 < n; k++) r_tri_core(b, &p[0], &p[k], &p[k + 1], job);
    }
}

/* ---- public triangle and span entry points -------------------------------------------- */

void e_raster_tri_flat(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                       const e_rvert *v2, e_color c)
{
    const r_job job = { .mode = R_FLAT, .color = c };
    r_tri(b, v0, v1, v2, &job);
}

void e_raster_tri_tex(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                      const e_rvert *v2, const e_texture *tex, const e_color *lut)
{
    const r_job job = { .mode = R_TEX, .tex = tex, .lut = lut };
    r_tri(b, v0, v1, v2, &job);
}

void e_raster_tri_floor(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                        const e_rvert *v2, const e_floor *f, const e_texture *tex,
                        const e_color *lut)
{
    const r_job job = { .mode = R_FLOOR, .tex = tex, .lut = lut, .floor = f };
    if (f->h == 0) return;
    r_tri(b, v0, v1, v2, &job);
}
