/*
 * e_world.c - the map: cells, sloped cells, instances and their props, and the
 * active chunk set. The rules are documented in e_world.h.
 */
#include "e_world_internal.h"

#include <string.h>

E_STATIC_ASSERT(E_CELL_SIZE == ((e_fx)1 << E_CELL_SHIFT), cell_shift_matches_cell_size);
E_STATIC_ASSERT(E_CHUNK_CELLS == (1 << E_CHUNK_CELLS_SHIFT), chunk_cells_match_their_shift);
E_STATIC_ASSERT(E_CHUNK_SIZE == ((e_fx)1 << E_CHUNK_SHIFT), chunk_shift_matches_chunk_size);
E_STATIC_ASSERT(E_ACTIVE_CHUNKS_SIDE >= 1, active_set_is_not_empty);

/* Largest map side in chunks, so that every coordinate fits in e_fx. */
#define E_WORLD_MAX_CHUNKS_SIDE 1023

const e_cell e_world_border_cell = { E_WORLD_BORDER_HEIGHT, 0, E_CELL_SOLID, 0 };

/* ------------------------------------------------------------------------- */
/* Init and cells                                                            */
/* ------------------------------------------------------------------------- */

void e_world_init(e_world *w, const e_game_data *data)
{
    E_ASSERT(w != NULL && data != NULL);
    E_ASSERT(data->version == E_ASSETS_VERSION);
    E_ASSERT(data->chunks != NULL);
    E_ASSERT(data->chunks_w >= 1 && data->chunks_w <= E_WORLD_MAX_CHUNKS_SIDE);
    E_ASSERT(data->chunks_h >= 1 && data->chunks_h <= E_WORLD_MAX_CHUNKS_SIDE);

    memset(w, 0, sizeof *w);
    w->data = data;
    w->chunks_w = (int32_t)data->chunks_w;
    w->chunks_h = (int32_t)data->chunks_h;
    w->cells_w = w->chunks_w * E_CHUNK_CELLS;
    w->cells_h = w->chunks_h * E_CHUNK_CELLS;
    w->size_x = w->chunks_w * E_CHUNK_SIZE;
    w->size_z = w->chunks_h * E_CHUNK_SIZE;
    w->active_count = 0;
}

const e_cell *e_world_cell_at(const e_world *w, int cx, int cz)
{
    return e_world_cell(w, cx, cz);
}

const e_cell *e_world_cell_at_pos(const e_world *w, e_fx x, e_fx z)
{
    return e_world_cell(w, e_world_cell_coord(x), e_world_cell_coord(z));
}

int e_world_in_water(const e_world *w, e_fx x, e_fx y, e_fx z)
{
    const e_cell *c = e_world_cell_at_pos(w, x, z);
    return (c->flags & E_CELL_WATER) && y <= e_cell_top(c) + E_WATER_REACH;
}

/* ------------------------------------------------------------------------- */
/* Sloped cells                                                              */
/* ------------------------------------------------------------------------- */

const e_slope *e_world_slope_at(const e_world *w, int cx, int cz)
{
    const e_cell *c = e_world_cell(w, cx, cz);
    const e_chunk *ch;
    if (!(c->flags & E_CELL_SLOPED)) return NULL;
    ch = e_world_chunk_of_cell(w, cx, cz);
    E_ASSERT(ch->slopes != NULL && c->slope < ch->nslopes);
    return &ch->slopes[c->slope];
}

/* Corner k of a slope, in metres. */
static E_INLINE e_fx slope_h(const e_slope *s, int k)
{
    return (e_fx)s->h[k] * E_HEIGHT_STEP;
}

/* (a * t) / E_CELL_SIZE for a height difference a and an offset t in a cell. */
static E_INLINE e_fx slope_scale(e_fx a, e_fx t)
{
    return (e_fx)(((int64_t)a * t) >> E_CELL_SHIFT);
}

e_fx e_slope_eval(const e_slope *s, e_fx u, e_fx v)
{
    e_fx nw = slope_h(s, E_SLOPE_NW);
    if (u >= v)
        return nw + slope_scale(slope_h(s, E_SLOPE_NE) - nw, u) +
               slope_scale(slope_h(s, E_SLOPE_SE) - slope_h(s, E_SLOPE_NE), v);
    return nw + slope_scale(slope_h(s, E_SLOPE_SE) - slope_h(s, E_SLOPE_SW), u) +
           slope_scale(slope_h(s, E_SLOPE_SW) - nw, v);
}

/* ------------------------------------------------------------------------- */
/* Instances and props                                                       */
/* ------------------------------------------------------------------------- */

const e_instance *e_world_instance(const e_world *w, uint16_t i, e_vec3 *pos)
{
    const e_game_data *d = w->data;
    const e_instance *in;
    int32_t c;
    if (d->instances == NULL || i >= d->ninstances) {
        E_FAIL("e_world_instance: index out of range");
        return NULL;
    }
    in = &d->instances[i];
    if (pos != NULL) {
        /* Its position is relative to the chunk whose list holds it. */
        for (c = 0; c < w->chunks_w * w->chunks_h; c++) {
            const e_chunk *ch = &d->chunks[c];
            if (ch->ninstances != 0 && in >= ch->instances && in < ch->instances + ch->ninstances) {
                pos->x = (c % w->chunks_w) * E_CHUNK_SIZE + E_VTX_TO_FX(in->x);
                pos->y = E_VTX_TO_FX(in->y);
                pos->z = (c / w->chunks_w) * E_CHUNK_SIZE + E_VTX_TO_FX(in->z);
                break;
            }
        }
    }
    return in;
}

int e_world_prop(const e_world *w, uint16_t instance, uint8_t key, int32_t *value)
{
    /* The props are sorted by instance, then key: a binary search. */
    const e_game_data *d = w->data;
    uint32_t lo = 0, hi = d->nprops;
    uint32_t want = ((uint32_t)instance << 8) | key;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        const e_prop *p = &d->props[mid];
        uint32_t k = ((uint32_t)p->instance << 8) | p->key;
        if (k == want) {
            if (value != NULL) *value = p->value;
            return 1;
        }
        if (k < want) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Active chunks                                                             */
/* ------------------------------------------------------------------------- */

void e_world_update_active(e_world *w, e_fx x, e_fx z)
{
    int32_t ccx = (int32_t)(x >> E_CHUNK_SHIFT), ccz = (int32_t)(z >> E_CHUNK_SHIFT);
    int32_t x0, z0, x1, z1, cx, cz;
    uint32_t n = 0;
    int side = e_world_window_side(w);

    if (ccx < 0) ccx = 0;
    if (ccx > w->chunks_w - 1) ccx = w->chunks_w - 1;
    if (ccz < 0) ccz = 0;
    if (ccz > w->chunks_h - 1) ccz = w->chunks_h - 1;
    x0 = ccx - side / 2;
    z0 = ccz - side / 2;
    x1 = x0 + side;
    z1 = z0 + side;
    if (x0 < 0) x0 = 0;
    if (z0 < 0) z0 = 0;
    if (x1 > w->chunks_w) x1 = w->chunks_w;
    if (z1 > w->chunks_h) z1 = w->chunks_h;

    if (w->active_count != 0 && x0 == w->active_x0 && z0 == w->active_z0 &&
        x1 == w->active_x1 && z1 == w->active_z1) {
        return;
    }
    for (cz = z0; cz < z1; ++cz) {
        for (cx = x0; cx < x1; ++cx) {
            const e_chunk *ch = &w->data->chunks[cz * w->chunks_w + cx];
            e_world_active *a = &w->active[n++];
            E_ASSERT(ch->cells != NULL); /* compressed chunks are not supported */
            a->chunk = ch;
            a->cx = (int16_t)cx;
            a->cz = (int16_t)cz;
        }
    }
    w->active_x0 = x0;
    w->active_z0 = z0;
    w->active_x1 = x1;
    w->active_z1 = z1;
    w->active_count = n;
}

const e_chunk *e_world_active_chunk(const e_world *w, uint32_t i, int *cx, int *cz)
{
    const e_world_active *a;
    if (i >= w->active_count) {
        E_FAIL("e_world_active_chunk: index out of range");
        return NULL;
    }
    a = &w->active[i];
    if (cx != NULL) *cx = a->cx;
    if (cz != NULL) *cz = a->cz;
    return a->chunk;
}
