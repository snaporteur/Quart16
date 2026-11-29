/*
 * e_raster_clip.c - the 2D guard-band clipper (e_raster_clip_guard): once per
 * triangle that reaches beyond E_RASTER_GUARD pixels from the screen origin.
 * The conventions are in e_raster.h.
 */
#include "e_raster_internal.h"

/* 1 when p is on the kept side of one guard-band edge: x (axis 0) or y
 * (axis 1), at +R_GUARD (sign > 0) or -R_GUARD (sign < 0). */
static int r_inside(const e_rvert *p, int axis, int sign)
{
    int32_t c = axis ? p->y : p->x;
    return sign > 0 ? c <= R_GUARD : c >= -R_GUARD;
}

/* Point where the segment from i (inside) to o (outside) crosses the boundary. Computed
 * from the inside end so that both triangles sharing an edge get the same point. Once per
 * clipped triangle: 64-bit divisions are fine here. */
static void r_clip_point(e_rvert *out, const e_rvert *i, const e_rvert *o, int axis, int sign)
{
    int32_t ci = axis ? i->y : i->x, co = axis ? o->y : o->x;
    int32_t bound = sign > 0 ? R_GUARD : -R_GUARD;
    int64_t num = (int64_t)bound - ci, den = (int64_t)co - ci; /* t = num / den in [0, 1) */
    int32_t oi = axis ? i->x : i->y, oo = axis ? o->x : o->y;
    int64_t wi = i->invz ? i->invz : 1, wo = o->invz ? o->invz : 1;
    int64_t wd, wn, sp, w;
    if (den < 0) {
        num = -num;
        den = -den;
    }
    /* 0 <= num < den < 2^32 and 1 <= w < 2^16: every product below fits in 63 bits. */
    out->x = out->y = 0;
    if (axis) {
        out->y = bound;
        out->x = (int32_t)(oi + ((int64_t)oo - oi) * num / den);
    } else {
        out->x = bound;
        out->y = (int32_t)(oi + ((int64_t)oo - oi) * num / den);
    }
    /* 1/z is linear in screen space: w(t) = wi + (wo - wi) * t, rounded. */
    w = wi + ((wo - wi) * num * 2 + (wo >= wi ? den : -den)) / (2 * den);
    out->invz = (uint16_t)(w < 1 ? 1 : w > 65535 ? 65535 : w);
    /* u and v follow the perspective-correct parameter sp = t * wo / w(t), in Q30. */
    wd = wi * den + (wo - wi) * num; /* den * w(t) > 0 */
    wn = num * wo;                   /* <= wd * wo / wi */
    while (wn >= (INT64_C(1) << 32) || wd >= (INT64_C(1) << 32)) {
        wd >>= 1;
        wn >>= 1;
    }
    sp = wd > 0 ? (wn * (INT64_C(1) << 30)) / wd : 0;
    out->u = (int32_t)((uint32_t)i->u +
                       (uint32_t)(int32_t)((((int64_t)o->u - i->u) * sp) >> 30));
    out->v = (int32_t)((uint32_t)i->v +
                       (uint32_t)(int32_t)((((int64_t)o->v - i->v) * sp) >> 30));
}

/* One Sutherland-Hodgman pass against one guard-band edge: writes the clipped
 * polygon to out and returns its vertex count. */
static int r_clip_poly(e_rvert *out, const e_rvert *in, int n, int axis, int sign)
{
    int k, m = 0;
    for (k = 0; k < n; k++) {
        const e_rvert *p = &in[k], *q = &in[k + 1 < n ? k + 1 : 0];
        int pin = r_inside(p, axis, sign), qin = r_inside(q, axis, sign);
        if (pin) out[m++] = *p;
        if (pin != qin) {
            if (pin)
                r_clip_point(&out[m++], p, q, axis, sign);
            else
                r_clip_point(&out[m++], q, p, axis, sign);
        }
    }
    return m;
}

int e_raster_clip_guard(const e_rvert *v0, const e_rvert *v1, const e_rvert *v2,
                        e_rvert out[E_RASTER_CLIP_MAX])
{
    e_rvert pa[E_RASTER_CLIP_MAX + 1], pb[E_RASTER_CLIP_MAX + 1];
    int n = 3, k;
    R_PROF_T0(t0);
    R_PROF_COUNT(clips);
    pa[0] = *v0;
    pa[1] = *v1;
    pa[2] = *v2;
    n = r_clip_poly(pb, pa, n, 0, -1);
    n = r_clip_poly(pa, pb, n, 0, 1);
    n = r_clip_poly(pb, pa, n, 1, -1);
    n = r_clip_poly(pa, pb, n, 1, 1);
    if (n < 3) n = 0;
    for (k = 0; k < n; k++) out[k] = pa[k];
    R_PROF_ADD(clip_us, t0);
    return n;
}
