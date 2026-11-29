/*
 * e_render_clip.c - clipping a view-space triangle against the near plane
 * (e_clip_near, e_rendering.h). Only for the triangles that cross it.
 */
#include "e_rendering.h"

/* The point of segment [i, o] on Z = E_NEAR, from the inside end i. */
static void r_clip_point(e_clipv *out, const e_clipv *i, const e_clipv *o)
{
    int64_t num = (int64_t)E_NEAR - i->p.z;    /* <= 0 */
    int64_t den = (int64_t)o->p.z - i->p.z;    /* < 0 */
    out->p.x = i->p.x + (e_fx)(((int64_t)o->p.x - i->p.x) * num / den);
    out->p.y = i->p.y + (e_fx)(((int64_t)o->p.y - i->p.y) * num / den);
    out->p.z = E_NEAR;
    out->u = (int32_t)((int64_t)i->u + ((int64_t)o->u - i->u) * num / den);
    out->v = (int32_t)((int64_t)i->v + ((int64_t)o->v - i->v) * num / den);
}

int e_clip_near(const e_clipv in[3], e_clipv out[4])
{
    int n = 0, k;
    for (k = 0; k < 3; k++) {
        const e_clipv *a = &in[k], *b = &in[k == 2 ? 0 : k + 1];
        int ain = a->p.z >= E_NEAR, bin = b->p.z >= E_NEAR;
        if (ain) out[n++] = *a;
        if (ain != bin) {
            if (ain)
                r_clip_point(&out[n++], a, b);
            else
                r_clip_point(&out[n++], b, a);
        }
    }
    return n;
}
