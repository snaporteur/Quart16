/*
 * e_world_volume.c - the volumes of the placed objects (e_volume, e_assets.h):
 * finding the ones over some cells, their geometry (a convex base clipped to a
 * footprint, planar top and bottom) and the zones that contain a point. The
 * rules are documented in e_world.h.
 */
#include "e_world_internal.h"

/* Most points of a base clipped by a rectangle. */
#define VOL_CLIP_MAX (E_VOLUME_MAX_POINTS + 4)

/* ---- Iteration ----------------------------------------------------------- */

void e_world_vol_begin(e_vol_iter *it, const e_world *w, int cx0, int cx1, int cz0, int cz1)
{
    it->w = w;
    it->cx0 = cx0 < 0 ? 0 : cx0;
    it->cz0 = cz0 < 0 ? 0 : cz0;
    it->cx1 = cx1 >= w->cells_w ? w->cells_w - 1 : cx1;
    it->cz1 = cz1 >= w->cells_h ? w->cells_h - 1 : cz1;
    it->kx0 = it->cx0 >> E_CHUNK_CELLS_SHIFT;
    it->kx1 = it->cx1 >> E_CHUNK_CELLS_SHIFT;
    it->kz1 = it->cz1 >> E_CHUNK_CELLS_SHIFT;
    it->kx = it->kx0;
    it->kz = it->cz0 >> E_CHUNK_CELLS_SHIFT;
    it->i = 0;
    if (it->cx0 > it->cx1 || it->cz0 > it->cz1 || w->data->volumes == NULL) it->kz = it->kz1 + 1;
}

const e_volume *e_world_vol_next(e_vol_iter *it)
{
    const e_world *w = it->w;
    while (it->kz <= it->kz1) {
        const e_chunk *ch = &w->data->chunks[it->kz * w->chunks_w + it->kx];
        while (it->i < ch->nvols) {
            const e_volref *r = &ch->vols[it->i++];
            /* The chunk's first cell. */
            int bx = it->kx << E_CHUNK_CELLS_SHIFT, bz = it->kz << E_CHUNK_CELLS_SHIFT;
            if (bx + r->x1 < it->cx0 || bx + r->x0 > it->cx1 || bz + r->z1 < it->cz0 ||
                bz + r->z0 > it->cz1)
                continue;
            {
                const e_volume *v = &w->data->volumes[r->volume];
                unsigned gone = E_ENTS_ABSENT | E_ENTS_KILLED;
                if (!(v->flags & E_VOL_ZONE)) gone |= E_ENTS_NOT_SOLID;
                if (e_world_ent_has(w, v->entity, gone)) continue;
                return v;
            }
        }
        it->i = 0;
        if (++it->kx > it->kx1) {
            it->kx = it->kx0;
            it->kz++;
        }
    }
    return NULL;
}

/* ---- Geometry ------------------------------------------------------------ */

e_fx e_vplane_eval(const e_volume *v, const e_vplane *p, e_fx x, e_fx z)
{
    return e_world_vplane(v, p, x, z);
}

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

int e_world_vol_span(const e_volume *v, e_fx x0, e_fx x1, e_fx z0, e_fx z1, e_fx *bot,
                     e_fx *top)
{
    e_vxz p[VOL_CLIP_MAX];
    int n = vol_clip(v, x0, x1, z0, z1, p), k;
    if (n == 0) return 0;
    *bot = e_world_vplane(v, &v->bottom, p[0].x, p[0].z);
    *top = e_world_vplane(v, &v->top, p[0].x, p[0].z);
    for (k = 1; k < n; k++) {
        *bot = e_fxmin(*bot, e_world_vplane(v, &v->bottom, p[k].x, p[k].z));
        *top = e_fxmax(*top, e_world_vplane(v, &v->top, p[k].x, p[k].z));
    }
    return 1;
}

int e_world_vol_extent(const e_volume *v, int axis_z, e_fx lo, e_fx hi, e_fx *mn, e_fx *mx)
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

int e_world_vol_contains(const e_volume *v, e_fx x, e_fx z)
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

/* ---- Zones --------------------------------------------------------------- */

int e_world_zones_at(const e_world *w, e_vec3 p, e_world_zone *out, int max)
{
    e_vol_iter it;
    const e_volume *v;
    int n = 0, k, dup;
    int cx = e_world_cell_coord(p.x), cz = e_world_cell_coord(p.z);
    e_world_vol_begin(&it, w, cx, cx, cz, cz);
    while ((v = e_world_vol_next(&it)) != NULL) {
        if (!(v->flags & E_VOL_ZONE) || !e_world_vol_contains(v, p.x, p.z)) continue;
        if (p.y < e_world_vplane(v, &v->bottom, p.x, p.z) ||
            p.y > e_world_vplane(v, &v->top, p.x, p.z))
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

/* ---- Entities ------------------------------------------------------------- */

int e_world_ent_holds(const e_world *w, int ent, e_fx x, e_fx z, e_fx half_w, e_fx y,
                      e_fx height)
{
    uint32_t i;
    for (i = 0; i < w->data->nvolumes; i++) {
        const e_volume *v = &w->data->volumes[i];
        e_fx bot, top;
        if ((int)v->entity == ent + 1 && (v->flags & E_VOL_BLOCKS) &&
            e_world_vol_span(v, x - half_w, x + half_w, z - half_w, z + half_w, &bot, &top) &&
            y < top && y + height > bot) {
            return 1;
        }
    }
    return 0;
}
