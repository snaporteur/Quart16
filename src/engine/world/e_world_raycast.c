/*
 * e_world_raycast.c - a segment against the cells (a DDA over the grid) and the
 * blocking volumes (Cyrus-Beck). The rules are documented in e_world.h.
 */
#include "e_world_internal.h"

/*
 * Points of the segment are t = num / den with den > 0: t = 0 is 0 / 1, t = 1 is
 * 1 / 1, and the crossing of a boundary at distance d along X is d / |dx|.
 * y(t) < top  <=>  dy * num < (top - y0) * den, with no division.
 */
static int grid_raycast(const e_world *w, e_vec3 from, e_vec3 to, e_fx *hit_t)
{
    e_fx dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    int cx = e_world_cell_coord(from.x), cz = e_world_cell_coord(from.z);
    int ex = e_world_cell_coord(to.x), ez = e_world_cell_coord(to.z);
    int sx = dx > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
    int64_t ax = dx >= 0 ? (int64_t)dx : -(int64_t)dx;
    int64_t az = dz >= 0 ? (int64_t)dz : -(int64_t)dz;
    /* Distance along each axis from `from` to the next boundary crossed. */
    int64_t distx = dx > 0 ? (int64_t)(cx + 1) * E_CELL_SIZE - from.x
                           : (int64_t)from.x - (int64_t)cx * E_CELL_SIZE;
    int64_t distz = dz > 0 ? (int64_t)(cz + 1) * E_CELL_SIZE - from.z
                           : (int64_t)from.z - (int64_t)cz * E_CELL_SIZE;
    int64_t in_n = 0, in_d = 1, out_n, out_d;
    int32_t steps = (int32_t)((ex > cx ? ex - cx : cx - ex) + (ez > cz ? ez - cz : cz - ez));

    for (;;) {
        int last = steps == 0;
        int step_x = 0;
        int64_t rel = (int64_t)e_cell_top(e_world_cell(w, cx, cz)) - from.y;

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

/* Crossing of the segment from -> to with v (Cyrus-Beck): the fraction where
 * it enters, in 16.16, or -1 when it misses. A segment that starts inside hits
 * at 0. */
static e_fx vol_ray(const e_volume *v, e_vec3 from, e_vec3 to)
{
    int64_t tin = 0, tout = E_FX_ONE;
    int k;
    /* The planes of the prism: its sides, its top, its bottom; f0 and f1 are
     * the (scaled) distances of the two ends outside each plane. */
    for (k = 0; k < v->npts + 2; k++) {
        int64_t f0, f1;
        if (k < v->npts) {
            const e_vxz *a = &v->pts[k], *b = &v->pts[k + 1 < v->npts ? k + 1 : 0];
            int64_t ex = (int64_t)b->x - a->x, ez = (int64_t)b->z - a->z;
            f0 = ex * ((int64_t)from.z - a->z) - ez * ((int64_t)from.x - a->x);
            f1 = ex * ((int64_t)to.z - a->z) - ez * ((int64_t)to.x - a->x);
        } else if (k == v->npts) {
            f0 = (int64_t)from.y - e_world_vplane(v, &v->top, from.x, from.z);
            f1 = (int64_t)to.y - e_world_vplane(v, &v->top, to.x, to.z);
        } else {
            f0 = (int64_t)e_world_vplane(v, &v->bottom, from.x, from.z) - from.y;
            f1 = (int64_t)e_world_vplane(v, &v->bottom, to.x, to.z) - to.y;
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

int e_world_raycast(const e_world *w, e_vec3 from, e_vec3 to, e_fx *hit_t)
{
    e_fx t = E_FX_ONE;
    int hit = grid_raycast(w, from, to, &t);
    e_vol_iter it;
    const e_volume *v;
    /* Volumes over the cells of the segment's bounding box. */
    e_world_vol_begin(&it, w, e_world_cell_coord(e_fxmin(from.x, to.x)),
                      e_world_cell_coord(e_fxmax(from.x, to.x)),
                      e_world_cell_coord(e_fxmin(from.z, to.z)),
                      e_world_cell_coord(e_fxmax(from.z, to.z)));
    while ((v = e_world_vol_next(&it)) != NULL) {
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
