/*
 * e_world.c - cell grid, active chunks, box movement and raycast (task T6).
 * The rules are documented in e_world.h.
 */
#include "e_world.h"

#include <string.h>

E_STATIC_ASSERT(E_CELL_SIZE == ((e_fx)1 << E_CELL_SHIFT), cell_shift_matches_cell_size);
E_STATIC_ASSERT(E_CHUNK_CELLS == 16, chunk_is_16_cells_wide);
E_STATIC_ASSERT(E_CHUNK_SIZE == ((e_fx)1 << E_CHUNK_SHIFT), chunk_shift_matches_chunk_size);
E_STATIC_ASSERT(E_ACTIVE_CHUNKS_SIDE >= 1, active_set_is_not_empty);

/* Largest map side in chunks, so that every coordinate fits in e_fx. */
#define E_WORLD_MAX_CHUNKS_SIDE 1023

/* Largest sub-step of e_world_move_box on each axis: half a cell. */
#define E_MOVE_SUBSTEP_SHIFT (E_CELL_SHIFT - 1)

/* Returned outside the map. */
static const e_cell e_world_border = { E_WORLD_BORDER_HEIGHT, 0, E_CELL_SOLID, 0 };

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
    const e_chunk *ch;
    if ((uint32_t)cx >= (uint32_t)w->cells_w || (uint32_t)cz >= (uint32_t)w->cells_h) {
        return &e_world_border;
    }
    ch = &w->data->chunks[(cz >> 4) * w->chunks_w + (cx >> 4)];
    if (E_UNLIKELY(ch->cells == NULL)) {
        E_FAIL("e_world_cell_at: compressed chunks are not supported");
        return &e_world_border;
    }
    return &ch->cells[((cz & 15) << 4) | (cx & 15)];
}

const e_cell *e_world_cell_at_pos(const e_world *w, e_fx x, e_fx z)
{
    return e_world_cell_at(w, (int)(x >> E_CELL_SHIFT), (int)(z >> E_CELL_SHIFT));
}

/* ------------------------------------------------------------------------- */
/* Sloped cells                                                              */
/* ------------------------------------------------------------------------- */

const e_slope *e_world_slope_at(const e_world *w, int cx, int cz)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    const e_chunk *ch;
    if (!(c->flags & E_CELL_SLOPED)) return NULL;
    ch = &w->data->chunks[(cz >> 4) * w->chunks_w + (cx >> 4)];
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

/* Height of the terrain at (x, z). */
static e_fx terrain_at(const e_world *w, e_fx x, e_fx z)
{
    int cx = (int)(x >> E_CELL_SHIFT), cz = (int)(z >> E_CELL_SHIFT);
    const e_cell *c = e_world_cell_at(w, cx, cz);
    if (!(c->flags & E_CELL_SLOPED)) return e_cell_top(c);
    return e_slope_eval(e_world_slope_at(w, cx, cz), x & (E_CELL_SIZE - 1),
                        z & (E_CELL_SIZE - 1));
}

/* Highest point of cell (cx, cz) inside the footprint [x0, x1) x [z0, z1). */
static e_fx cell_top_over(const e_world *w, int cx, int cz, const e_cell *c, e_fx x0,
                          e_fx x1, e_fx z0, e_fx z1)
{
    const e_slope *s;
    e_fx bx, bz, u0, u1, v0, v1, top, t0, t1;
    if (!(c->flags & E_CELL_SLOPED)) return e_cell_top(c);
    s = e_world_slope_at(w, cx, cz);
    bx = (e_fx)cx * E_CELL_SIZE;
    bz = (e_fx)cz * E_CELL_SIZE;
    u0 = e_fxmax(x0 - bx, 0);
    u1 = e_fxmin(x1 - bx, E_CELL_SIZE);
    v0 = e_fxmax(z0 - bz, 0);
    v1 = e_fxmin(z1 - bz, E_CELL_SIZE);
    /* Each triangle is a plane, so the highest point of the covered rectangle
     * is one of its corners or a point where the diagonal u == v crosses it. */
    top = e_fxmax(e_fxmax(e_slope_eval(s, u0, v0), e_slope_eval(s, u1, v0)),
                  e_fxmax(e_slope_eval(s, u0, v1), e_slope_eval(s, u1, v1)));
    t0 = e_fxmax(u0, v0);
    t1 = e_fxmin(u1, v1);
    if (t0 <= t1) {
        top = e_fxmax(top, e_fxmax(e_slope_eval(s, t0, t0), e_slope_eval(s, t1, t1)));
    }
    return top;
}

/* ------------------------------------------------------------------------- */
/* Volumes                                                                   */
/* ------------------------------------------------------------------------- */

/* Iterates the volumes listed by the chunks over the cells [cx0, cx1] x
 * [cz0, cz1] whose cell rectangle overlaps them. A volume over two chunks is
 * returned twice: every use below gives the same result for a repeat. */
typedef struct {
    const e_world *w;
    int cx0, cx1, cz0, cz1;     /* cells */
    int kx0, kx1, kz1, kx, kz;  /* chunks */
    uint32_t i;
} vol_iter;

static void vol_begin(vol_iter *it, const e_world *w, int cx0, int cx1, int cz0, int cz1)
{
    it->w = w;
    it->cx0 = cx0 < 0 ? 0 : cx0;
    it->cz0 = cz0 < 0 ? 0 : cz0;
    it->cx1 = cx1 >= w->cells_w ? w->cells_w - 1 : cx1;
    it->cz1 = cz1 >= w->cells_h ? w->cells_h - 1 : cz1;
    it->kx0 = it->cx0 >> 4;
    it->kx1 = it->cx1 >> 4;
    it->kz1 = it->cz1 >> 4;
    it->kx = it->kx0;
    it->kz = it->cz0 >> 4;
    it->i = 0;
    if (it->cx0 > it->cx1 || it->cz0 > it->cz1 || w->data->volumes == NULL) it->kz = it->kz1 + 1;
}

static const e_volume *vol_next(vol_iter *it)
{
    const e_world *w = it->w;
    while (it->kz <= it->kz1) {
        const e_chunk *ch = &w->data->chunks[it->kz * w->chunks_w + it->kx];
        while (it->i < ch->nvols) {
            const e_volref *r = &ch->vols[it->i++];
            int bx = it->kx << 4, bz = it->kz << 4;
            if (bx + r->x1 < it->cx0 || bx + r->x0 > it->cx1 || bz + r->z1 < it->cz0 ||
                bz + r->z0 > it->cz1)
                continue;
            return &w->data->volumes[r->volume];
        }
        it->i = 0;
        if (++it->kx > it->kx1) {
            it->kx = it->kx0;
            it->kz++;
        }
    }
    return NULL;
}

/* Iterates the volumes over the footprint [x0, x1) x [z0, z1). */
static void vol_begin_rect(vol_iter *it, const e_world *w, e_fx x0, e_fx x1, e_fx z0, e_fx z1)
{
    vol_begin(it, w, (int)(x0 >> E_CELL_SHIFT), (int)((x1 - 1) >> E_CELL_SHIFT),
              (int)(z0 >> E_CELL_SHIFT), (int)((z1 - 1) >> E_CELL_SHIFT));
}

e_fx e_vplane_eval(const e_volume *v, const e_vplane *p, e_fx x, e_fx z)
{
    if (p->gx == 0 && p->gz == 0) return p->h0;
    return p->h0 + e_fxmul(p->gx, x - v->pts[0].x) + e_fxmul(p->gz, z - v->pts[0].z);
}

/* Most points of a base clipped by a rectangle. */
#define VOL_CLIP_MAX (E_VOLUME_MAX_POINTS + 4)

/* Keeps the part of polygon in[0..n) where s * (coordinate axis - bound) >= 0. */
static int vol_clip_plane(const e_vxz *in, int n, e_vxz *out, int axis_z, e_fx bound, int s)
{
    int k, m = 0;
    for (k = 0; k < n; k++) {
        const e_vxz *a = &in[k], *b = &in[k + 1 < n ? k + 1 : 0];
        e_fx ca = axis_z ? a->z : a->x, cb = axis_z ? b->z : b->x;
        int ia = s > 0 ? ca >= bound : ca <= bound;
        int ib = s > 0 ? cb >= bound : cb <= bound;
        if (ia) out[m++] = *a;
        if (ia != ib) {
            /* The edge crosses the line at the coordinate `bound`. */
            int64_t num = (int64_t)bound - ca, den = (int64_t)cb - ca;
            e_vxz p;
            if (axis_z) {
                p.z = bound;
                p.x = a->x + (e_fx)(((int64_t)(b->x - a->x) * num) / den);
            } else {
                p.x = bound;
                p.z = a->z + (e_fx)(((int64_t)(b->z - a->z) * num) / den);
            }
            out[m++] = p;
        }
    }
    return m;
}

/* The base of v clipped to [x0, x1] x [z0, z1] (E_FX_MIN / E_FX_MAX leave a
 * side open), in out; returns its point count, 0 when the overlap has no area. */
static int vol_clip(const e_volume *v, e_fx x0, e_fx x1, e_fx z0, e_fx z1, e_vxz *out)
{
    e_vxz tmp[VOL_CLIP_MAX];
    int64_t area = 0;
    int n = v->npts, k;
    n = vol_clip_plane(v->pts, n, tmp, 0, x0, 1);
    n = vol_clip_plane(tmp, n, out, 0, x1, -1);
    n = vol_clip_plane(out, n, tmp, 1, z0, 1);
    n = vol_clip_plane(tmp, n, out, 1, z1, -1);
    if (n < 3) return 0;
    for (k = 1; k + 1 < n; k++) {
        area += (int64_t)(out[k].x - out[0].x) * (out[k + 1].z - out[0].z) -
                (int64_t)(out[k].z - out[0].z) * (out[k + 1].x - out[0].x);
    }
    return area != 0 ? n : 0;
}

/* Lowest bottom and highest top of v over its overlap with the footprint;
 * 0 when they do not overlap. */
static int vol_span(const e_volume *v, e_fx x0, e_fx x1, e_fx z0, e_fx z1, e_fx *bot, e_fx *top)
{
    e_vxz p[VOL_CLIP_MAX];
    int n = vol_clip(v, x0, x1, z0, z1, p), k;
    if (n == 0) return 0;
    *bot = e_vplane_eval(v, &v->bottom, p[0].x, p[0].z);
    *top = e_vplane_eval(v, &v->top, p[0].x, p[0].z);
    for (k = 1; k < n; k++) {
        *bot = e_fxmin(*bot, e_vplane_eval(v, &v->bottom, p[k].x, p[k].z));
        *top = e_fxmax(*top, e_vplane_eval(v, &v->top, p[k].x, p[k].z));
    }
    return 1;
}

/* Extent of v along X (axis_z == 0) or Z inside the band [lo, hi] of the other
 * axis: *mn and *mx; 0 when it has no area there. */
static int vol_extent(const e_volume *v, int axis_z, e_fx lo, e_fx hi, e_fx *mn, e_fx *mx)
{
    e_vxz p[VOL_CLIP_MAX];
    int n = axis_z ? vol_clip(v, lo, hi, E_FX_MIN, E_FX_MAX, p)
                   : vol_clip(v, E_FX_MIN, E_FX_MAX, lo, hi, p);
    int k;
    if (n == 0) return 0;
    *mn = *mx = axis_z ? p[0].z : p[0].x;
    for (k = 1; k < n; k++) {
        e_fx c = axis_z ? p[k].z : p[k].x;
        *mn = e_fxmin(*mn, c);
        *mx = e_fxmax(*mx, c);
    }
    return 1;
}

/* Is (x, z) inside the base of v? Like a cell, the base holds its west and
 * north edges, not its east and south ones (outward normal towards -X, or
 * -Z along X), so that two volumes or a volume and a cell sharing an edge
 * never both hold a point. */
static int vol_contains(const e_volume *v, e_fx x, e_fx z)
{
    int k;
    for (k = 0; k < v->npts; k++) {
        const e_vxz *a = &v->pts[k], *b = &v->pts[k + 1 < v->npts ? k + 1 : 0];
        int64_t f = (int64_t)(b->x - a->x) * (z - a->z) - (int64_t)(b->z - a->z) * (x - a->x);
        /* outward normal of the edge: (-(b.z - a.z), b.x - a.x) */
        int keeps = b->z > a->z || (b->z == a->z && b->x < a->x);
        if (f > 0 || (f == 0 && !keeps)) return 0;
    }
    return 1;
}

/* Crossing of the segment from -> to with v (Cyrus-Beck): the fraction where
 * it enters, in 16.16, or -1 when it misses. A segment that starts inside hits
 * at 0. */
static e_fx vol_ray(const e_volume *v, e_vec3 from, e_vec3 to)
{
    int64_t tin = 0, tout = E_FX_ONE;
    int k;
    for (k = 0; k < v->npts + 2; k++) {
        int64_t f0, f1;
        if (k < v->npts) {
            const e_vxz *a = &v->pts[k], *b = &v->pts[k + 1 < v->npts ? k + 1 : 0];
            int64_t ex = (int64_t)b->x - a->x, ez = (int64_t)b->z - a->z;
            f0 = ex * ((int64_t)from.z - a->z) - ez * ((int64_t)from.x - a->x);
            f1 = ex * ((int64_t)to.z - a->z) - ez * ((int64_t)to.x - a->x);
        } else if (k == v->npts) {
            f0 = (int64_t)from.y - e_vplane_eval(v, &v->top, from.x, from.z);
            f1 = (int64_t)to.y - e_vplane_eval(v, &v->top, to.x, to.z);
        } else {
            f0 = (int64_t)e_vplane_eval(v, &v->bottom, from.x, from.z) - from.y;
            f1 = (int64_t)e_vplane_eval(v, &v->bottom, to.x, to.z) - to.y;
        }
        if (f0 > 0 && f1 > 0) return -1;
        if (f0 > 0) {
            int64_t t = (f0 * E_FX_ONE) / (f0 - f1);
            if (t > tin) tin = t;
        } else if (f1 > 0) {
            int64_t t = (-f0 * E_FX_ONE + (f1 - f0) - 1) / (f1 - f0);
            if (t < tout) tout = t;
        }
        if (tin > tout) return -1;
    }
    return (e_fx)tin;
}

e_fx e_world_height_at(const e_world *w, e_fx x, e_fx z)
{
    e_fx h = terrain_at(w, x, z);
    int cx = (int)(x >> E_CELL_SHIFT), cz = (int)(z >> E_CELL_SHIFT);
    vol_iter it;
    const e_volume *v;
    vol_begin(&it, w, cx, cx, cz, cz);
    while ((v = vol_next(&it)) != NULL) {
        if ((v->flags & E_VOL_BLOCKS) && vol_contains(v, x, z))
            h = e_fxmax(h, e_vplane_eval(v, &v->top, x, z));
    }
    return h;
}

int e_world_zones_at(const e_world *w, e_vec3 p, e_world_zone *out, int max)
{
    vol_iter it;
    const e_volume *v;
    int n = 0, k, dup;
    int cx = (int)(p.x >> E_CELL_SHIFT), cz = (int)(p.z >> E_CELL_SHIFT);
    vol_begin(&it, w, cx, cx, cz, cz);
    while ((v = vol_next(&it)) != NULL) {
        if (!(v->flags & E_VOL_ZONE) || !vol_contains(v, p.x, p.z)) continue;
        if (p.y < e_vplane_eval(v, &v->bottom, p.x, p.z) ||
            p.y > e_vplane_eval(v, &v->top, p.x, p.z))
            continue;
        for (dup = 0, k = 0; k < n && k < max; k++) dup |= out[k].volume == v;
        if (dup) continue;
        if (n < max) {
            out[n].volume = v;
            out[n].tag = v->tag;
            out[n].instance = v->instance;
        }
        n++;
    }
    return n;
}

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
/* Movement                                                                  */
/* ------------------------------------------------------------------------- */

/* Result of scanning a footprint. */
typedef struct {
    e_fx floor;           /* highest top among the non-blocking cells and volumes */
    int blocked;          /* something blocks */
    e_fx lo, hi;          /* lowest and highest coordinate of the blocking things
                             along the axis (inside the footprint's band) */
} e_scan;

/* Scans the footprint [x0, x1) x [z0, z1) of a body whose feet are at `feet`
 * and `height` tall. A cell blocks when it is the border or its top within the
 * footprint is above feet + E_STEP_MAX, or above the feet for a steep cell. A
 * blocking volume is ignored when its bottom is at or above the head, blocks
 * when its top is above feet + E_STEP_MAX, else is a floor. lo / hi are along
 * X (axis_z == 0) or Z (axis_z == 1). */
static e_scan scan_footprint(const e_world *w, e_fx x0, e_fx x1, e_fx z0, e_fx z1, e_fx feet,
                             e_fx height, int axis_z)
{
    int cx0 = (int)(x0 >> E_CELL_SHIFT), cx1 = (int)((x1 - 1) >> E_CELL_SHIFT);
    int cz0 = (int)(z0 >> E_CELL_SHIFT), cz1 = (int)((z1 - 1) >> E_CELL_SHIFT);
    e_fx limit = feet + E_STEP_MAX;
    int cx, cz;
    vol_iter it;
    const e_volume *v;
    e_scan r;
    r.floor = E_FX_MIN;
    r.blocked = 0;
    r.lo = E_FX_MAX;
    r.hi = E_FX_MIN;
    for (cz = cz0; cz <= cz1; ++cz) {
        for (cx = cx0; cx <= cx1; ++cx) {
            const e_cell *c = e_world_cell_at(w, cx, cz);
            e_fx top = cell_top_over(w, cx, cz, c, x0, x1, z0, z1);
            if (c == &e_world_border || top > limit ||
                ((c->flags & E_CELL_STEEP) && top > limit - E_STEP_MAX)) {
                e_fx k = (e_fx)(axis_z ? cz : cx) * E_CELL_SIZE;
                r.blocked = 1;
                r.lo = e_fxmin(r.lo, k);
                r.hi = e_fxmax(r.hi, k + E_CELL_SIZE);
            } else if (top > r.floor) {
                r.floor = top;
            }
        }
    }
    vol_begin_rect(&it, w, x0, x1, z0, z1);
    while ((v = vol_next(&it)) != NULL) {
        e_fx bot, top, mn, mx;
        if (!(v->flags & E_VOL_BLOCKS) || !vol_span(v, x0, x1, z0, z1, &bot, &top)) continue;
        if (height > 0 && bot >= feet + height) continue; /* overhead: walk under it */
        if (top > limit) {
            if (!(axis_z ? vol_extent(v, 1, x0, x1, &mn, &mx)
                         : vol_extent(v, 0, z0, z1, &mn, &mx)))
                continue;
            r.blocked = 1;
            r.lo = e_fxmin(r.lo, mn);
            r.hi = e_fxmax(r.hi, mx);
        } else if (top > r.floor) {
            r.floor = top;
        }
    }
    return r;
}

/* Highest floor under the footprint: the cell tops, and the tops of the
 * blocking volumes up to `limit`. */
static e_fx floor_below(const e_world *w, e_fx x, e_fx z, e_fx half_w, e_fx limit)
{
    int cx0 = (int)((x - half_w) >> E_CELL_SHIFT), cx1 = (int)((x + half_w - 1) >> E_CELL_SHIFT);
    int cz0 = (int)((z - half_w) >> E_CELL_SHIFT), cz1 = (int)((z + half_w - 1) >> E_CELL_SHIFT);
    int cx, cz;
    e_fx floor = E_FX_MIN;
    vol_iter it;
    const e_volume *v;
    E_ASSERT(half_w > 0);
    for (cz = cz0; cz <= cz1; ++cz) {
        for (cx = cx0; cx <= cx1; ++cx) {
            const e_cell *c = e_world_cell_at(w, cx, cz);
            e_fx top = cell_top_over(w, cx, cz, c, x - half_w, x + half_w, z - half_w,
                                     z + half_w);
            if (top > floor) floor = top;
        }
    }
    vol_begin_rect(&it, w, x - half_w, x + half_w, z - half_w, z + half_w);
    while ((v = vol_next(&it)) != NULL) {
        e_fx bot, top;
        if (!(v->flags & E_VOL_BLOCKS) ||
            !vol_span(v, x - half_w, x + half_w, z - half_w, z + half_w, &bot, &top))
            continue;
        if (top <= limit && top > floor) floor = top;
    }
    return floor;
}

e_fx e_world_floor_under(const e_world *w, e_fx x, e_fx z, e_fx half_w)
{
    return floor_below(w, x, z, half_w, E_FX_MAX);
}

e_fx e_world_floor_at(const e_world *w, e_fx x, e_fx z, e_fx half_w, e_fx y)
{
    return floor_below(w, x, z, half_w, y + E_STEP_MAX);
}

/* Lowest bottom of a blocking volume at or above `head` over the footprint;
 * E_FX_MAX when there is none. */
static e_fx ceiling_above(const e_world *w, e_fx x, e_fx z, e_fx half_w, e_fx head)
{
    e_fx c = E_FX_MAX;
    vol_iter it;
    const e_volume *v;
    vol_begin_rect(&it, w, x - half_w, x + half_w, z - half_w, z + half_w);
    while ((v = vol_next(&it)) != NULL) {
        e_fx bot, top;
        if (!(v->flags & E_VOL_BLOCKS) ||
            !vol_span(v, x - half_w, x + half_w, z - half_w, z + half_w, &bot, &top))
            continue;
        if (bot >= head && bot < c) c = bot;
    }
    return c;
}

/* Moves the body by d along one axis (0 = X, 1 = Z), stopping flush against
 * blocking cells, then steps up onto the floor it now covers. */
static void move_axis(const e_world *w, e_body *b, e_fx d, int axis_z)
{
    e_fx hw = b->half_w;
    e_fx *p = axis_z ? &b->z : &b->x;
    e_fx q = axis_z ? b->x : b->z;
    e_fx np = *p + d;
    e_scan s;

    if (d == 0) return;
    s = axis_z ? scan_footprint(w, q - hw, q + hw, np - hw, np + hw, b->y, b->height, 1)
               : scan_footprint(w, np - hw, np + hw, q - hw, q + hw, b->y, b->height, 0);
    if (s.blocked) {
        /* Flush against the first blocking cell or volume, never backwards. */
        if (d > 0) {
            np = e_fxmax(*p, e_fxmin(np, s.lo - hw));
        } else {
            np = e_fxmin(*p, e_fxmax(np, s.hi + hw));
        }
        s = axis_z ? scan_footprint(w, q - hw, q + hw, np - hw, np + hw, b->y, b->height, 1)
                   : scan_footprint(w, np - hw, np + hw, q - hw, q + hw, b->y, b->height, 0);
    }
    *p = np;
    if (s.floor > b->y) {
        b->y = s.floor;
        if (b->vy < 0) b->vy = 0;
        b->on_ground = 1;
    }
}

void e_world_move_box(const e_world *w, e_body *b, e_fx dx, e_fx dz, e_fx dt)
{
    e_fx m = e_fxmax(e_fxabs(dx), e_fxabs(dz));
    int32_t n = (int32_t)((m + ((e_fx)1 << E_MOVE_SUBSTEP_SHIFT) - 1) >> E_MOVE_SUBSTEP_SHIFT);
    int was_ground = b->on_ground;
    e_fx vy0, floor, ny;
    int32_t i;

    E_ASSERT(b->half_w > 0);
    if (n > 0) {
        /* n sub-steps of at most half a cell; the last one takes the rest. */
        e_fx sx = dx / n, sz = dz / n;
        for (i = 0; i < n; ++i) {
            e_fx ex = i == n - 1 ? dx - sx * (n - 1) : sx;
            e_fx ez = i == n - 1 ? dz - sz * (n - 1) : sz;
            move_axis(w, b, ex, 0);
            move_axis(w, b, ez, 1);
        }
    }

    /* Gravity, then landing or sticking to the floor. */
    was_ground |= b->on_ground;
    vy0 = b->vy;
    b->vy -= e_fxmul(E_GRAVITY, dt);
    ny = b->y + e_fxmul(b->vy, dt);
    if (b->vy > 0 && b->height > 0) {
        /* A volume above the head stops the jump. */
        e_fx c = ceiling_above(w, b->x, b->z, b->half_w, b->y + b->height);
        if (ny + b->height > c) {
            ny = e_fxmax(b->y, c - b->height);
            b->vy = 0;
        }
    }
    floor = floor_below(w, b->x, b->z, b->half_w, b->y + E_STEP_MAX);
    if (ny <= floor || (was_ground && vy0 <= 0 && b->y - floor <= E_STEP_MAX)) {
        b->y = floor;
        b->vy = 0;
        b->on_ground = 1;
    } else {
        b->y = ny;
        b->on_ground = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Active chunks                                                             */
/* ------------------------------------------------------------------------- */

void e_world_update_active(e_world *w, e_fx x, e_fx z)
{
    int32_t ccx = (int32_t)(x >> E_CHUNK_SHIFT), ccz = (int32_t)(z >> E_CHUNK_SHIFT);
    int32_t x0, z0, x1, z1, cx, cz;
    uint32_t n = 0;

    if (ccx < 0) ccx = 0;
    if (ccx > w->chunks_w - 1) ccx = w->chunks_w - 1;
    if (ccz < 0) ccz = 0;
    if (ccz > w->chunks_h - 1) ccz = w->chunks_h - 1;
    x0 = ccx - E_ACTIVE_CHUNKS_SIDE / 2;
    z0 = ccz - E_ACTIVE_CHUNKS_SIDE / 2;
    x1 = x0 + E_ACTIVE_CHUNKS_SIDE;
    z1 = z0 + E_ACTIVE_CHUNKS_SIDE;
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
            E_ASSERT(ch->cells != NULL); /* version 1: uncompressed only */
            a->chunk = ch;
            a->cells = ch->cells;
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

/* ------------------------------------------------------------------------- */
/* Raycast                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * Points of the segment are t = num / den with den > 0: t = 0 is 0 / 1, t = 1 is
 * 1 / 1, and the crossing of a boundary at distance d along X is d / |dx|.
 * y(t) < top  <=>  dy * num < (top - y0) * den, with no division.
 */
static int grid_raycast(const e_world *w, e_vec3 from, e_vec3 to, e_fx *hit_t)
{
    e_fx dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    int cx = (int)(from.x >> E_CELL_SHIFT), cz = (int)(from.z >> E_CELL_SHIFT);
    int ex = (int)(to.x >> E_CELL_SHIFT), ez = (int)(to.z >> E_CELL_SHIFT);
    int sx = dx > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
    int64_t ax = dx >= 0 ? (int64_t)dx : -(int64_t)dx;
    int64_t az = dz >= 0 ? (int64_t)dz : -(int64_t)dz;
    /* Distance along each axis from `from` to the next boundary crossed. */
    int64_t distx = dx > 0 ? ((int64_t)(cx + 1) << E_CELL_SHIFT) - from.x
                           : (int64_t)from.x - ((int64_t)cx << E_CELL_SHIFT);
    int64_t distz = dz > 0 ? ((int64_t)(cz + 1) << E_CELL_SHIFT) - from.z
                           : (int64_t)from.z - ((int64_t)cz << E_CELL_SHIFT);
    int64_t in_n = 0, in_d = 1, out_n, out_d;
    int32_t steps = (int32_t)((ex > cx ? ex - cx : cx - ex) + (ez > cz ? ez - cz : cz - ez));

    for (;;) {
        int last = steps == 0;
        int step_x = 0;
        int64_t rel = (int64_t)e_cell_top(e_world_cell_at(w, cx, cz)) - from.y;

        if (last) {
            out_n = 1;
            out_d = 1;
        } else {
            step_x = cx != ex && (cz == ez || distx * az <= distz * ax);
            out_n = step_x ? distx : distz;
            out_d = step_x ? ax : az;
        }

        /* The lowest point of the segment in this cell is at its entry when
         * rising (or level), at its exit when falling. */
        if (dy >= 0 ? (int64_t)dy * in_n < rel * in_d : (int64_t)dy * out_n < rel * out_d) {
            e_fx t;
            if ((int64_t)dy * in_n < rel * in_d) {
                t = (e_fx)((in_n << E_FX_SHIFT) / in_d);
            } else {
                /* Falling through the top inside the cell: y(t) == top. */
                t = (e_fx)((-rel << E_FX_SHIFT) / -(int64_t)dy);
            }
            if (hit_t != NULL) *hit_t = e_fxclamp(t, 0, E_FX_ONE);
            return 1;
        }
        if (last) break;

        in_n = out_n;
        in_d = out_d;
        if (step_x) {
            cx += sx;
            distx += E_CELL_SIZE;
        } else {
            cz += sz;
            distz += E_CELL_SIZE;
        }
        --steps;
    }
    if (hit_t != NULL) *hit_t = E_FX_ONE;
    return 0;
}

int e_world_raycast(const e_world *w, e_vec3 from, e_vec3 to, e_fx *hit_t)
{
    e_fx t = E_FX_ONE;
    int hit = grid_raycast(w, from, to, &t);
    vol_iter it;
    const e_volume *v;
    /* Volumes over the cells of the segment's bounding box. */
    vol_begin(&it, w, (int)(e_fxmin(from.x, to.x) >> E_CELL_SHIFT),
              (int)(e_fxmax(from.x, to.x) >> E_CELL_SHIFT),
              (int)(e_fxmin(from.z, to.z) >> E_CELL_SHIFT),
              (int)(e_fxmax(from.z, to.z) >> E_CELL_SHIFT));
    while ((v = vol_next(&it)) != NULL) {
        e_fx tv;
        if (!(v->flags & E_VOL_BLOCKS)) continue;
        tv = vol_ray(v, from, to);
        if (tv >= 0 && tv < t) {
            t = tv;
            hit = 1;
        }
    }
    if (hit_t != NULL) *hit_t = t;
    return hit;
}
