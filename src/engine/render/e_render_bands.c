/*
 * e_render_bands.c - the screen as horizontal bands (stage 3 of the frame
 * pipeline, e_rendering.h): the kept triangles are sorted by band, then each
 * band is filled and presented.
 */
#include "e_render_internal.h"

#include <string.h>

/* How a kept triangle is filled. */
enum { R_FILL_FLAT, R_FILL_TEX, R_FILL_FLOOR };

/* A recycled setup slot: a node of a free list. */
typedef struct r_slot {
    struct r_slot *next;
} r_slot;

/* The setup cache while the bands are drawn. The slot of a triangle whose last
 * band is drawn goes back to a free list, so the cache holds at most the
 * triangles that cross a band boundary at the same time. */
typedef struct r_cache {
    e_arena *arena;
    e_rtri **setups;               /* e_render_bins.setups */
    void *free_flat, *free_tex;    /* free e_rtri / e_rtri_tex slots (r_slot) */
} r_cache;

/* ------------------------------------------------------------------------- */
/* Binning                                                                   */
/* ------------------------------------------------------------------------- */

/* Allocates n bytes of the frame arena for the setup cache, or NULL when it
 * has not that much room: the cache is optional, so a full arena must not
 * reach the overflow hook (which asserts in debug builds). */
static void *r_cache_alloc(e_arena *a, size_t n)
{
    if (e_arena_remaining(a) < n + E_MEM_ALIGN) return NULL;
    return e_arena_alloc(a, n);
}

void e_render_bin(e_render_frame *f, e_render_bins *bins)
{
    uint32_t i, s = 0;
    int band;

    /* A counting sort of the triangles by band. */
    memset(bins->count, 0, sizeof(bins->count));
    for (i = 0; i < f->ntris; i++) {
        int b0 = f->tris[i].bands & 15, b1 = f->tris[i].bands >> 4;
        for (band = b0; band <= b1; band++) bins->count[band]++;
    }
    bins->tri = E_ARENA_NEW(f->arena, uint16_t, f->nbin > 0 ? f->nbin : 1);
    for (band = 0; band < E_BAND_COUNT; band++) {
        bins->start[band] = s;
        s += bins->count[band];
    }
    if (bins->tri != NULL) {
        uint32_t fill[E_BAND_COUNT];
        memcpy(fill, bins->start, sizeof(fill));
        for (i = 0; i < f->ntris; i++) {
            int b0 = f->tris[i].bands & 15, b1 = f->tris[i].bands >> 4;
            for (band = b0; band <= b1; band++) bins->tri[fill[band]++] = (uint16_t)i;
        }
    } else {
        memset(bins->count, 0, sizeof(bins->count));
    }
    /* The setup cache: one pointer per triangle, filled lazily (r_draw). */
    bins->setups = NULL;
    if (f->r->raster_path == E_RASTER_PATH_CACHED && f->ntris > 0) {
        bins->setups = (e_rtri **)r_cache_alloc(f->arena, sizeof(e_rtri *) * f->ntris);
        if (bins->setups != NULL) memset(bins->setups, 0, sizeof(e_rtri *) * f->ntris);
    }
}

/* ------------------------------------------------------------------------- */
/* One triangle in one band                                                  */
/* ------------------------------------------------------------------------- */

/* A setup slot (an e_rtri, or the t of an e_rtri_tex when tex), or NULL. */
static e_rtri *r_slot_get(r_cache *c, int tex)
{
    void **head = tex ? &c->free_tex : &c->free_flat;
    r_slot *s = (r_slot *)*head;
    if (s != NULL) {
        *head = s->next;
        return (e_rtri *)(void *)s;
    }
    if (tex) {
        e_rtri_tex *x = (e_rtri_tex *)r_cache_alloc(c->arena, sizeof(e_rtri_tex));
        return x != NULL ? &x->t : NULL;
    }
    return (e_rtri *)r_cache_alloc(c->arena, sizeof(e_rtri));
}

/* Gives a slot of r_slot_get back. */
static void r_slot_put(r_cache *c, e_rtri *q, int tex)
{
    void **head = tex ? &c->free_tex : &c->free_flat;
    r_slot *s = (r_slot *)(void *)q;
    s->next = (r_slot *)*head;
    *head = s;
}

/* Fills a triangle into band b with one colour row: from its prepared setup
 * p, or with e_raster_tri_* when p is NULL (E_RASTER_PATH_IMMEDIATE). */
static void r_fill(const e_band *b, const e_rtri *p, int fill, const e_rvert *v0,
                   const e_rvert *v1, const e_rvert *v2, const e_floor *floor,
                   const e_texture *tex, const e_color *lut, e_color col)
{
    if (p != NULL) {
        if (fill == R_FILL_TEX)
            e_raster_draw_tex(b, (const e_rtri_tex *)p, tex, lut);
        else if (fill == R_FILL_FLOOR)
            e_raster_draw_floor(b, p, floor, tex, lut);
        else
            e_raster_draw_flat(b, p, col);
    } else {
        if (fill == R_FILL_TEX)
            e_raster_tri_tex(b, v0, v1, v2, tex, lut);
        else if (fill == R_FILL_FLOOR)
            e_raster_tri_floor(b, v0, v1, v2, floor, tex, lut);
        else
            e_raster_tri_flat(b, v0, v1, v2, col);
    }
}

/*
 * Draws kept triangle ti into band b, number `band`.
 *
 * The triangle's band-independent setup (e_raster_prep*) is made at the first
 * band that draws it, and used for all its fog slices there. When the triangle
 * spans more bands, the setup goes to a cache slot (frame arena) that the next
 * bands reuse and that is recycled after its last band; otherwise, or when the
 * arena is full, it lives on the stack for this draw only (the next band then
 * prepares it again: slower, same pixels, nothing dropped).
 */
static void r_draw(const e_render_frame *f, r_cache *cache, const e_band *b, int band,
                   uint32_t ti)
{
    const e_game_data *d = f->data;
    const e_render_tri *t = &f->tris[ti];
    const e_material *mat = &d->materials[t->mat];
    const e_rvert *v0 = &f->verts[t->v[0]], *v1 = &f->verts[t->v[1]], *v2 = &f->verts[t->v[2]];
    const e_texture *tex = NULL;
    const e_palette *pal;
    const e_render_plane *pl = NULL;
    const e_floor *floor = NULL;
    const e_rtri *p = NULL;
    e_rtri_tex local;
    int fill, sliced = 0;

    switch (t->kind) {
    case E_RENDER_TEX:
        tex = &d->textures[mat->texture];
        pal = &d->palettes[tex->palette];
        fill = R_FILL_TEX;
        break;
    case E_RENDER_FLOOR:
        pl = &f->planes[t->plane];
        floor = &pl->floor;
        if (mat->texture != E_NO_TEXTURE) tex = &d->textures[mat->texture];
        pal = &d->palettes[tex ? tex->palette : mat->palette];
        fill = tex ? R_FILL_FLOOR : R_FILL_FLAT;
        sliced = pl->sliced && !(mat->flags & E_MAT_NO_FOG);
        break;
    default:
        pal = &d->palettes[mat->palette];
        fill = R_FILL_FLAT;
        break;
    }

    if (f->r->raster_path != E_RASTER_PATH_IMMEDIATE) {
        e_rtri *q = cache->setups != NULL ? cache->setups[ti] : NULL;
        if (q == NULL) {
            if (cache->setups != NULL && band < (t->bands >> 4)) {
                q = r_slot_get(cache, fill == R_FILL_TEX);
                cache->setups[ti] = q;
            }
            if (q == NULL) q = &local.t;
            if (fill == R_FILL_TEX)
                (void)e_raster_prep_tex((e_rtri_tex *)q, v0, v1, v2);
            else
                (void)e_raster_prep(q, v0, v1, v2,
                                    fill == R_FILL_FLAT ? E_RPREP_FLAT : E_RPREP_EDGES);
        }
        p = q;
    }

    if (!sliced) {
        const e_color *lut = e_palette_row(pal, t->fog, t->light);
        r_fill(b, p, fill, v0, v1, v2, floor, tex, lut, lut[mat->color]);
    } else {
        /* A floor below the camera: one draw per fog slice, into a sub-band
         * limited to the slice's rows (pixel-exact whatever the split). */
        int32_t ymin = v0->y, ymax = v0->y, ra, rb;
        int lv;
        if (v1->y < ymin) ymin = v1->y;
        if (v1->y > ymax) ymax = v1->y;
        if (v2->y < ymin) ymin = v2->y;
        if (v2->y > ymax) ymax = v2->y;
        /* The rows [ra, rb) of the triangle inside the band. */
        ra = e_raster_first_px(ymin);
        rb = e_raster_first_px(ymax);
        if (ra < b->y0) ra = b->y0;
        if (rb > b->y0 + b->h) rb = b->y0 + b->h;
        for (lv = E_FOG_LEVELS - 1; lv >= 0 && ra < rb; lv--) {
            int32_t lo = pl->rows[lv + 1] > ra ? pl->rows[lv + 1] : ra;
            int32_t hi = pl->rows[lv] < rb ? pl->rows[lv] : rb;
            e_band sb;
            const e_color *lut;
            if (lo >= hi) continue;
            sb.color = b->color + (size_t)(lo - b->y0) * (size_t)b->stride;
            sb.depth = b->depth + (size_t)(lo - b->y0) * E_SCREEN_W;
            sb.y0 = lo;
            sb.h = hi - lo;
            sb.stride = b->stride;
            lut = e_palette_row(pal, (unsigned)lv, t->light);
            r_fill(&sb, p, fill, v0, v1, v2, floor, tex, lut, lut[mat->color]);
        }
    }
    if (cache->setups != NULL && cache->setups[ti] != NULL && band == (t->bands >> 4)) {
        r_slot_put(cache, cache->setups[ti], fill == R_FILL_TEX);
        cache->setups[ti] = NULL;
    }
}

/* ------------------------------------------------------------------------- */
/* The band loop                                                             */
/* ------------------------------------------------------------------------- */

void e_render_draw_bands(e_render_frame *f, const e_render_bins *bins, e_target_fn target,
                         e_present_fn present, void *user, uint32_t *raster_us,
                         uint32_t *present_us)
{
    e_renderer *r = f->r;
    r_cache cache;
    const e_color clear = r->no_world ? r->no_world_color : r->data->sky_color;
    int band;

    cache.arena = f->arena;
    cache.setups = bins->setups;
    cache.free_flat = NULL;
    cache.free_tex = NULL;
    *raster_us = 0;
    *present_us = 0;

    for (band = 0; band < E_BAND_COUNT; band++) {
        e_band b;
        uint32_t ta = e_platform_time_us(), tb, k;
        int platform_memory;
        b.y0 = band * E_BAND_H;
        b.h = E_BAND_H;
        b.depth = r->band_depth;
        b.color = NULL;
        b.stride = E_SCREEN_W;
        if (target != NULL) {
            /* The platform's own memory for the band colour (e_render_to). */
            b.color = target(user, b.y0, E_BAND_H, &b.stride);
            E_ASSERT(b.color == NULL || b.stride >= E_SCREEN_W);
            if (b.stride < E_SCREEN_W) b.color = NULL;
            tb = e_platform_time_us();
            *present_us += tb - ta;
            ta = tb;
        }
        if (b.color == NULL) {
            b.color = r->band_color;
            b.stride = E_SCREEN_W;
        }
        /* Platform memory is often slow video memory: write each colour pixel
         * once, the sky only where nothing was drawn (e_band_fill_sky). Same
         * pixels as clearing to the sky colour first. */
        platform_memory = b.color != r->band_color;
        if (platform_memory)
            e_band_clear_depth(&b);
        else
            e_band_clear(&b, clear);
        for (k = 0; k < bins->count[band]; k++)
            r_draw(f, &cache, &b, band, bins->tri[bins->start[band] + k]);
        if (platform_memory) e_band_fill_sky(&b, clear);
        e_overlay_draw(&r->overlay, r->data->font, r->data->ui, &b);
        tb = e_platform_time_us();
        present(user, b.y0, E_BAND_H, b.color);
        *raster_us += tb - ta;
        *present_us += e_platform_time_us() - tb;
    }
}
