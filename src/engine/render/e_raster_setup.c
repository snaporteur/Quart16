/*
 * e_raster_setup.c - the band-independent setup of a triangle (e_raster_prep,
 * e_raster_prep_tex): vertices sorted by y, the three edges, and the attribute
 * planes of its mode. Once per triangle and frame. The conventions are in
 * e_raster.h and e_raster_internal.h.
 */
#include "e_raster_internal.h"

/* a * r / 2^e, saturated to int32. Any int64 a, 0 <= r < 2^31, any e. Setup only. */
static int32_t r_mulrcp(int64_t a, int32_t r, int e)
{
    int neg = a < 0;
    uint64_t ua = neg ? (uint64_t)0 - (uint64_t)a : (uint64_t)a;
    uint64_t p;
    if (ua >> 32) {
        int k = r_msb((uint32_t)(ua >> 32)) + 1;
        ua >>= k;
        e -= k;
    }
    p = ua * (uint64_t)r; /* < 2^63 */
    if (e >= 0) {
        p = e >= 63 ? 0 : p >> e;
    } else {
        int s = -e;
        p = (s > 31 || p > (0x7FFFFFFFu >> s)) ? 0x7FFFFFFFu : p << s;
    }
    if (p > 0x7FFFFFFFu) p = 0x7FFFFFFFu;
    return neg ? -(int32_t)p : (int32_t)p;
}

/* Edge from a to b with a->y <= b->y. Depends only on the two endpoints. */
static void r_edge_make(e_redge *ed, const e_rvert *a, const e_rvert *b)
{
    int32_t dy = b->y - a->y, dx = b->x - a->x, s;
    int e, r;
    ed->j0 = e_raster_first_px(a->y);
    ed->j1 = e_raster_first_px(b->y);
    if (ed->j1 <= ed->j0) {
        ed->x = ed->s = 0;
        return;
    }
    r = r_rcp((uint32_t)dy, &e);
    s = r_mulrcp((int64_t)dx * 65536, r, e);
    ed->s = (uint32_t)s;
    ed->x = (uint32_t)((a->x - 8) * 4096) +
            (uint32_t)(int32_t)(((int64_t)(16 * ed->j0 + 8 - a->y) * s) >> 4);
}

/* What the planes of one triangle are computed from. */
typedef struct r_setup {
    int32_t x0, y0, dx1, dy1, dx2, dy2; /* vertex 0 and the deltas to 1 and 2, 28.4 */
    int32_t r;                          /* 1/|area2| ~= r * 2^-e, sign in neg */
    int e, neg;
} r_setup;

/* Returns 0 for a triangle without area. */
static int r_setup_make(r_setup *s, const e_rvert *v0, const e_rvert *v1, const e_rvert *v2)
{
    int64_t area;
    s->x0 = v0->x;
    s->y0 = v0->y;
    s->dx1 = v1->x - v0->x;
    s->dy1 = v1->y - v0->y;
    s->dx2 = v2->x - v0->x;
    s->dy2 = v2->y - v0->y;
    area = (int64_t)s->dx1 * s->dy2 - (int64_t)s->dx2 * s->dy1; /* |area| < 2^31 */
    if (area == 0) return 0;
    s->neg = area < 0;
    s->r = r_rcp((uint32_t)(s->neg ? -area : area), &s->e);
    return 1;
}

/* The plane through the values a0, a1, a2 at the three vertices. */
static void r_plane_make(e_rplane *p, const r_setup *s, int64_t a0, int64_t a1, int64_t a2)
{
    int64_t d1 = a1 - a0, d2 = a2 - a0;
    int64_t nx = d1 * s->dy2 - d2 * s->dy1;
    int64_t ny = d2 * s->dx1 - d1 * s->dx2;
    int32_t gx, gy;
    if (s->neg) {
        nx = -nx;
        ny = -ny;
    }
    /* Per pixel: the deltas are in 1/16 px, so the gradient per 28.4 unit times 16. */
    gx = r_mulrcp(nx * 16, s->r, s->e);
    gy = r_mulrcp(ny * 16, s->r, s->e);
    p->gx = (uint32_t)gx;
    p->gy = (uint32_t)gy;
    /* Value at the centre of pixel (0, 0), i.e. (8, 8) in 28.4. */
    p->c = (uint32_t)(a0 + (((int64_t)gx * (8 - s->x0) + (int64_t)gy * (8 - s->y0)) >> 4));
}

/* Sorts the vertices by y and builds the three edges. Returns 0 when the triangle has no
 * area or covers no row. */
static int r_edges(e_rtri *t, const e_rvert *v0, const e_rvert *v1, const e_rvert *v2)
{
    const e_rvert *a = v0, *m = v1, *c = v2, *tmp;
    int64_t cross;

    if (m->y < a->y) { tmp = a; a = m; m = tmp; }
    if (c->y < m->y) { tmp = m; m = c; c = tmp; }
    if (m->y < a->y) { tmp = a; a = m; m = tmp; }

    cross = (int64_t)(c->x - a->x) * (m->y - a->y) - (int64_t)(m->x - a->x) * (c->y - a->y);
    if (cross == 0) return 0;
    t->long_left = (uint8_t)(cross < 0);
    r_edge_make(&t->ac, a, c);
    if (t->ac.j0 >= t->ac.j1) return 0;
    r_edge_make(&t->am, a, m);
    r_edge_make(&t->mc, m, c);
    return 1;
}

/* Perspective-correct textured triangle (e_rtri_tex). q is invz normalised so that the
 * largest vertex value is in [2^29, 2^30); uq = (u - ubase) * q >> us (same for v), so u at
 * a pixel is ubase + uq * 2^us / q. */

static int r_msb64(uint64_t a)
{
    return (a >> 32) ? 32 + r_msb((uint32_t)(a >> 32)) : r_msb((uint32_t)a);
}

static void r_texp_make(e_rtri_tex *p, const r_setup *s, const e_rvert *v0, const e_rvert *v1,
                        const e_rvert *v2)
{
    int32_t w0 = r_invz(v0), w1 = r_invz(v1), w2 = r_invz(v2), wm = w0;
    int qs;
    int64_t q0, q1, q2, pu1, pu2, pv1, pv2, m;
    if (w1 > wm) wm = w1;
    if (w2 > wm) wm = w2;
    qs = 29 - r_msb((uint32_t)wm);
    q0 = (int64_t)w0 << qs;
    q1 = (int64_t)w1 << qs;
    q2 = (int64_t)w2 << qs;

    r_plane_make(&p->t.z, s, (int64_t)w0 << 15, (int64_t)w1 << 15, (int64_t)w2 << 15);
    r_plane_make(&p->q, s, q0, q1, q2);

    p->ubase = (uint32_t)v0->u;
    p->vbase = (uint32_t)v0->v;
    pu1 = (int64_t)(int32_t)((uint32_t)v1->u - p->ubase) * q1;
    pu2 = (int64_t)(int32_t)((uint32_t)v2->u - p->ubase) * q2;
    pv1 = (int64_t)(int32_t)((uint32_t)v1->v - p->vbase) * q1;
    pv2 = (int64_t)(int32_t)((uint32_t)v2->v - p->vbase) * q2;
    /* Keep |uq| < 2^29 at the vertices: headroom for the extrapolation at the edges. */
    m = (pu1 < 0 ? -pu1 : pu1) | (pu2 < 0 ? -pu2 : pu2);
    p->us = m >> 29 ? r_msb64((uint64_t)m) - 28 : 0;
    m = (pv1 < 0 ? -pv1 : pv1) | (pv2 < 0 ? -pv2 : pv2);
    p->vs = m >> 29 ? r_msb64((uint64_t)m) - 28 : 0;
    r_plane_make(&p->uq, s, 0, pu1 >> p->us, pu2 >> p->us);
    r_plane_make(&p->vq, s, 0, pv1 >> p->vs, pv2 >> p->vs);

    p->qx16 = p->q.gx << R_SEG_LOG2;
    p->uqx16 = p->uq.gx << R_SEG_LOG2;
    p->vqx16 = p->vq.gx << R_SEG_LOG2;
}

/* ---- prepared triangles --------------------------------------------------------------- */

int e_raster_in_guard(const e_rvert *v0, const e_rvert *v1, const e_rvert *v2)
{
    return v0->x >= -R_GUARD && v0->x <= R_GUARD && v0->y >= -R_GUARD && v0->y <= R_GUARD &&
           v1->x >= -R_GUARD && v1->x <= R_GUARD && v1->y >= -R_GUARD && v1->y <= R_GUARD &&
           v2->x >= -R_GUARD && v2->x <= R_GUARD && v2->y >= -R_GUARD && v2->y <= R_GUARD;
}

int e_raster_prep(e_rtri *t, const e_rvert *v0, const e_rvert *v1, const e_rvert *v2,
                  int planes)
{
    r_setup s;
    int in = e_raster_in_guard(v0, v1, v2);
    R_PROF_T0(t0);
    E_ASSERT(in);
    E_ASSERT(planes == E_RPREP_EDGES || planes == E_RPREP_FLAT);
    t->ok = 0;
    t->planes = (uint8_t)planes;
    t->pad = 0;
    if (!in || !r_edges(t, v0, v1, v2)) return 0;
    if (planes == E_RPREP_FLAT) {
        if (!r_setup_make(&s, v0, v1, v2)) return 0;
        r_plane_make(&t->z, &s, (int64_t)r_invz(v0) << 15, (int64_t)r_invz(v1) << 15,
                     (int64_t)r_invz(v2) << 15);
    }
    t->ok = 1;
    R_PROF_COUNT(tris);
    R_PROF_ADD(setup_us, t0);
    return 1;
}

int e_raster_prep_tex(e_rtri_tex *p, const e_rvert *v0, const e_rvert *v1, const e_rvert *v2)
{
    r_setup s;
    int in = e_raster_in_guard(v0, v1, v2);
    R_PROF_T0(t0);
    E_ASSERT(in);
    p->t.ok = 0;
    p->t.planes = R_PREP_TEX;
    p->t.pad = 0;
    if (!in || !r_edges(&p->t, v0, v1, v2) || !r_setup_make(&s, v0, v1, v2)) return 0;
    r_texp_make(p, &s, v0, v1, v2);
    p->t.ok = 1;
    R_PROF_COUNT(tris);
    R_PROF_ADD(setup_us, t0);
    return 1;
}
