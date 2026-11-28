/*
 * e_raster.c - band rasterizer (task T5). See e_raster.h for the conventions.
 *
 * Structure
 *   - Edges are walked top to bottom in 16.16 pixels. An edge's x at row j is
 *     x(j0) + slope * (j - j0), where j0 is the edge's own first row and both values depend
 *     only on the edge's two endpoints. Neighbouring triangles therefore compute the same x
 *     on a shared edge, and a band that starts in the middle of a triangle gets the same x as
 *     a band that starts at its top (integer stepping is exact).
 *   - The pixels of row j are [ceil(xl - 0.5), ceil(xr - 0.5)): left edge inclusive, right
 *     edge exclusive, and the rows of an edge are [ceil(y0 - 0.5), ceil(y1 - 0.5)): top
 *     inclusive, bottom exclusive. That is the top-left rule.
 *   - Attributes are planes over pixel indices: A(i, j) = c + gx*i + gy*j, in unsigned
 *     modular arithmetic. Only the values at covered pixels must fit; intermediate terms may
 *     wrap. Each row evaluates its start with one multiply, so rows never depend on the rows
 *     above them.
 *   - Divisions are reciprocals from the e_math.h LUT with one Newton step (~29 bits): a few
 *     per triangle, one per row of a horizontal plane, one per 16 pixels of a textured span.
 *
 * Fixed-point formats used here
 *   28.4   vertex x, y               16.16  edge x and slope (pixels), u, v (texels)
 *   16.15  depth plane (invz << 15)  4.28   floor ray component
 */
#include "e_raster.h"
#include "e_math.h"

#include <string.h>

/* Signed right shifts must be arithmetic (true for every compiler we target). */
E_STATIC_ASSERT((-1 >> 1) == -1, raster_arith_shift);
E_STATIC_ASSERT(((int64_t)-1 >> 1) == -1, raster_arith_shift64);
E_STATIC_ASSERT(E_SCREEN_W <= 2048 && E_SCREEN_H <= 2048, raster_screen_fits);
/* Guard band in 28.4: coordinate deltas stay below 2^15, so dx << 16 fits in 32 bits. */
#define R_GUARD (E_RASTER_GUARD * 16)
E_STATIC_ASSERT(2 * R_GUARD < 32768, raster_guard_fits);

#define R_SEG_LOG2 4               /* perspective correction every 16 pixels */
#define R_SEG (1 << R_SEG_LOG2)
#define R_FL_S 20                  /* floor u/v-per-depth coefficients: 12.20 */
#define R_FL_D 28                  /* floor ray component: 4.28 */

/* ---- reciprocals ---------------------------------------------------------------------- */
/*
 * The rasterizer needs reciprocals as a mantissa and an exponent (1/d = r * 2^-e), not in
 * 16.16: its divisors range from a few units to 2^31 and the results feed 64-bit products
 * with their own scaling. So it uses the normalised-mantissa core of e_recip (e_math.h,
 * T1: 257-entry LUT, linear interpolation, one Newton step, relative error < 2^-29) rather
 * than e_recip itself, and shares its LUT.
 */

/* Index of the most significant set bit, d >= 1. */
static E_INLINE int r_msb(uint32_t d)
{
    return 31 - e__clz32(d);
}

/* 1/d ~= r * 2^-e with r in [2^30, 2^31), d >= 1. About 29 correct bits. */
static E_INLINE int32_t r_rcp(uint32_t d, int *e)
{
    int n = r_msb(d);
    uint32_t r = e__recip_mant(d << (31 - n)); /* ~2^62 / (d << (31 - n)), <= 2^31 */
    *e = 31 + n;
    return r > 0x7FFFFFFFu ? 0x7FFFFFFF : (int32_t)r;
}

/* 65536 / n, for the last (short) segment of a textured span. */
static const uint16_t r_inv_n[R_SEG + 1] = {
    0, 65535, 32768, 21845, 16384, 13107, 10923, 9362, 8192, 7282, 6554, 5958, 5461, 5041,
    4681, 4369, 4096
};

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

/* (a * r) >> sh with a 32x32->64 signed multiply; only the shift crosses the word boundary.
 * Used once per 16-pixel segment. */
static E_INLINE uint32_t r_mulsh(int32_t a, int32_t r, int sh)
{
    int64_t p = (int64_t)a * r;
    uint32_t hi = (uint32_t)(p >> 32), lo = (uint32_t)p;
    if (sh >= 32) return (uint32_t)((int32_t)hi >> (sh - 32));
    if (sh <= 0) return lo;
    return (hi << (32 - sh)) | (lo >> sh);
}

/* ---- optional profile (E_PROFILE_RASTER, e_raster.h) ---------------------------------- */

e_raster_prof e_raster_profile;

#if defined(E_PROFILE_RASTER)
#  include "e_engine.h"   /* e_platform_time_us */
#  define R_PROF_T0(t) uint32_t t = e_platform_time_us()
#  define R_PROF_ADD(field, t) (e_raster_profile.field += e_platform_time_us() - (t))
#  define R_PROF_PX(field, n) (e_raster_profile.field += (uint32_t)(n))
#else
#  define R_PROF_T0(t) ((void)0)
#  define R_PROF_ADD(field, t) ((void)0)
#  define R_PROF_PX(field, n) ((void)0)
#endif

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

/* ---- inner loops ---------------------------------------------------------------------- */

/* Depth plane values are invz in 16.15, kept in [0, 2^31). Near the triangle edges a value
 * can step slightly out of that range (rounding); a span whose two ends are both in range is
 * in range everywhere, otherwise a slower loop clamps every pixel. Out-of-range values wrap
 * in modular arithmetic: [2^31, 3*2^30) means "above the max", [3*2^30, 2^32) "below 0". */
#define R_Z_OUT(z0, z1) (((z0) | (z1)) & 0x80000000u)

static E_INLINE uint32_t r_zclamp(uint32_t z)
{
    if (z >= 0xC0000000u) return 0;
    if (z >= 0x80000000u) return 0x7FFFFFFFu;
    return z;
}

static E_HOT void r_span_flat(e_color *c, uint16_t *d, int n, uint32_t z, uint32_t dz,
                              e_color col)
{
    do {
        uint32_t zz = z >> 15;
        if (zz > *d) {
            *d = (uint16_t)zz;
            *c = col;
        }
        c++;
        d++;
        z += dz;
    } while (--n);
}

static void r_span_flat_clamp(e_color *c, uint16_t *d, int n, uint32_t z, uint32_t dz,
                              e_color col)
{
    do {
        uint32_t zz = r_zclamp(z) >> 15;
        if (zz > *d) {
            *d = (uint16_t)zz;
            *c = col;
        }
        c++;
        d++;
        z += dz;
    } while (--n);
}

typedef struct r_texa {
    const uint8_t *tx;
    const e_color *lut;
    uint32_t umask, vmask; /* (w-1) and (h-1) << log2w */
    int vsh;               /* 16 - log2w */
    int key;               /* E_TEX_TRANSPARENT: index 0 is not drawn */
} r_texa;

static E_INLINE void r_texa_make(r_texa *t, const e_texture *tex, const e_color *lut)
{
    E_ASSERT(tex->log2w <= E_TEXTURE_MAX_LOG2 && tex->log2h <= E_TEXTURE_MAX_LOG2);
    t->tx = tex->texels;
    t->lut = lut;
    t->umask = (1u << tex->log2w) - 1u;
    t->vmask = ((1u << tex->log2h) - 1u) << tex->log2w;
    t->vsh = 16 - tex->log2w;
    t->key = (tex->flags & E_TEX_TRANSPARENT) != 0;
}

/*
 * Textured spans. One body, instantiated with constant flags so that the
 * compiler drops the unused tests: the fast loops have no branch besides the
 * depth test (and the colour key of transparent textures). u and v are
 * unsigned, so the texture wraps for free with the masks.
 *   zmode 0: interpolated depth;  1: interpolated depth, clamped (rare);
 *         2: constant depth (horizontal planes).
 */
static E_INLINE void r_span_tex_body(e_color *c, uint16_t *d, int n, uint32_t z,
                                     uint32_t dz, uint32_t u, uint32_t v, uint32_t du,
                                     uint32_t dv, const r_texa *t, int zmode, int key)
{
    const uint8_t *tx = t->tx;
    const e_color *lut = t->lut;
    const uint32_t um = t->umask, vm = t->vmask;
    const int vsh = t->vsh;
    do {
        uint32_t zz = zmode == 2 ? z : zmode == 1 ? r_zclamp(z) >> 15 : z >> 15;
        if (zz > *d) {
            unsigned i = tx[((v >> vsh) & vm) | ((u >> 16) & um)];
            if (!key || i != 0) {
                *d = (uint16_t)zz;
                *c = lut[i];
            }
        }
        c++;
        d++;
        if (zmode != 2) z += dz;
        u += du;
        v += dv;
    } while (--n);
}

static E_HOT void r_span_tex(e_color *c, uint16_t *d, int n, uint32_t z, uint32_t dz,
                             uint32_t u, uint32_t v, uint32_t du, uint32_t dv,
                             const r_texa *t)
{
    r_span_tex_body(c, d, n, z, dz, u, v, du, dv, t, 0, 0);
}

static E_HOT void r_span_tex_key(e_color *c, uint16_t *d, int n, uint32_t z, uint32_t dz,
                                 uint32_t u, uint32_t v, uint32_t du, uint32_t dv,
                                 const r_texa *t)
{
    r_span_tex_body(c, d, n, z, dz, u, v, du, dv, t, 0, 1);
}

static void r_span_tex_clamp(e_color *c, uint16_t *d, int n, uint32_t z, uint32_t dz,
                             uint32_t u, uint32_t v, uint32_t du, uint32_t dv,
                             const r_texa *t)
{
    r_span_tex_body(c, d, n, z, dz, u, v, du, dv, t, 1, t->key);
}

/* Constant depth: the horizontal-plane span. */
static E_HOT void r_span_hz(e_color *c, uint16_t *d, int n, uint16_t iz, uint32_t u,
                            uint32_t v, uint32_t du, uint32_t dv, const r_texa *t)
{
    if (t->key)
        r_span_tex_body(c, d, n, iz, 0, u, v, du, dv, t, 2, 1);
    else
        r_span_tex_body(c, d, n, iz, 0, u, v, du, dv, t, 2, 0);
}

/* ---- triangle setup ------------------------------------------------------------------- */

/* Edge from a to b with a->y <= b->y. Depends only on the two endpoints. */
static void r_edge_make(e_redge *ed, const e_rvert *a, const e_rvert *b)
{
    int32_t dy = b->y - a->y, dx = b->x - a->x, s;
    int e, r;
    ed->j0 = (a->y + 7) >> 4;
    ed->j1 = (b->y + 7) >> 4;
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

static E_INLINE uint32_t r_edge_at(const e_redge *ed, int j)
{
    return ed->x + ed->s * (uint32_t)(j - ed->j0);
}

/* Rows [j0, j1) of the band, with the left and right edge x (minus half a pixel) at j0. */
typedef struct r_trap {
    int j0, j1;
    uint32_t xl, sl, xr, sr;
} r_trap;

typedef struct r_setup {
    int32_t x0, y0, dx1, dy1, dx2, dy2; /* vertex 0 and the deltas to 1 and 2, 28.4 */
    int32_t r;                          /* 1/|area2| ~= r * 2^-e, sign in neg */
    int e, neg;
} r_setup;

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

static E_INLINE uint32_t r_plane_row(const e_rplane *p, int j)
{
    return p->c + p->gy * (uint32_t)j;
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

/* The prepared edges clipped to the rows of band b: the number of trapezoids (0..2)
 * written to t. */
static int r_traps(const e_band *b, const e_rtri *tr, r_trap t[2])
{
    int n = 0, by0 = b->y0, by1 = b->y0 + b->h, j0, j1;

    if (tr->ac.j1 <= by0 || tr->ac.j0 >= by1) return 0;
    j0 = tr->am.j0 > by0 ? tr->am.j0 : by0;
    j1 = tr->am.j1 < by1 ? tr->am.j1 : by1;
    if (j0 < j1) {
        uint32_t xa = r_edge_at(&tr->ac, j0), xb = r_edge_at(&tr->am, j0);
        t[n].j0 = j0;
        t[n].j1 = j1;
        if (tr->long_left) {
            t[n].xl = xa; t[n].sl = tr->ac.s; t[n].xr = xb; t[n].sr = tr->am.s;
        } else {
            t[n].xl = xb; t[n].sl = tr->am.s; t[n].xr = xa; t[n].sr = tr->ac.s;
        }
        n++;
    }
    j0 = tr->mc.j0 > by0 ? tr->mc.j0 : by0;
    j1 = tr->mc.j1 < by1 ? tr->mc.j1 : by1;
    if (j0 < j1) {
        uint32_t xa = r_edge_at(&tr->ac, j0), xb = r_edge_at(&tr->mc, j0);
        t[n].j0 = j0;
        t[n].j1 = j1;
        if (tr->long_left) {
            t[n].xl = xa; t[n].sl = tr->ac.s; t[n].xr = xb; t[n].sr = tr->mc.s;
        } else {
            t[n].xl = xb; t[n].sl = tr->mc.s; t[n].xr = xa; t[n].sr = tr->ac.s;
        }
        n++;
    }
    return n;
}

/* Pixel range of a row from the edge positions (x - 0.5, 16.16), clipped to the screen. */
#define R_ROW_SPAN(xl, xr, x0, x1)                                                    \
    do {                                                                              \
        x0 = ((int32_t)(xl) + 0xFFFF) >> 16;                                          \
        x1 = ((int32_t)(xr) + 0xFFFF) >> 16;                                          \
        if (x0 < 0) x0 = 0;                                                           \
        if (x1 > E_SCREEN_W) x1 = E_SCREEN_W;                                         \
    } while (0)

/* ---- fill modes ----------------------------------------------------------------------- */

static void r_fill_flat(const e_band *b, const r_trap *t, const e_rplane *pz, e_color col)
{
    uint32_t xl = t->xl, xr = t->xr, z = r_plane_row(pz, t->j0);
    const uint32_t gx = pz->gx;
    const size_t cs = (size_t)b->stride;
    e_color *crow = b->color + (size_t)(t->j0 - b->y0) * cs;
    uint16_t *drow = b->depth + (size_t)(t->j0 - b->y0) * E_SCREEN_W;
    int j, x0, x1;
    for (j = t->j0; j < t->j1; j++) {
        R_ROW_SPAN(xl, xr, x0, x1);
        if (x0 < x1) {
            int n = x1 - x0;
            uint32_t zs = z + gx * (uint32_t)x0, ze = zs + gx * (uint32_t)(n - 1);
            R_PROF_PX(flat_px, n);
            if (E_LIKELY(!R_Z_OUT(zs, ze)))
                r_span_flat(crow + x0, drow + x0, n, zs, gx, col);
            else
                r_span_flat_clamp(crow + x0, drow + x0, n, zs, gx, col);
        }
        xl += t->sl;
        xr += t->sr;
        z += pz->gy;
        crow += cs;
        drow += E_SCREEN_W;
    }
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
    int32_t w0 = v0->invz ? v0->invz : 1, w1 = v1->invz ? v1->invz : 1;
    int32_t w2 = v2->invz ? v2->invz : 1, wm = w0;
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

/* u and v at a point from q, uq, vq: one reciprocal, two multiplies. */
static E_INLINE void r_persp(const e_rtri_tex *p, uint32_t q, uint32_t uq, uint32_t vq,
                             uint32_t *u, uint32_t *v)
{
    int32_t qq = (int32_t)q, r;
    int e;
    if (qq < 1) qq = 1;
    r = r_rcp((uint32_t)qq, &e);
    *u = p->ubase + r_mulsh((int32_t)uq, r, e - p->us);
    *v = p->vbase + r_mulsh((int32_t)vq, r, e - p->vs);
}

static void r_fill_tex(const e_band *b, const r_trap *t, const e_rtri_tex *p, const r_texa *ta)
{
    uint32_t xl = t->xl, xr = t->xr;
    uint32_t zr = r_plane_row(&p->t.z, t->j0), qr = r_plane_row(&p->q, t->j0);
    uint32_t ur = r_plane_row(&p->uq, t->j0), vr = r_plane_row(&p->vq, t->j0);
    const uint32_t gz = p->t.z.gx;
    const size_t cs = (size_t)b->stride;
    e_color *crow = b->color + (size_t)(t->j0 - b->y0) * cs;
    uint16_t *drow = b->depth + (size_t)(t->j0 - b->y0) * E_SCREEN_W;
    int j, x0, x1;
    for (j = t->j0; j < t->j1; j++) {
        R_ROW_SPAN(xl, xr, x0, x1);
        if (x0 < x1) {
            int n = x1 - x0, slow;
            uint32_t ux = (uint32_t)x0;
            R_PROF_PX(tex_px, n);
            uint32_t z = zr + gz * ux, q = qr + p->q.gx * ux;
            uint32_t uq = ur + p->uq.gx * ux, vq = vr + p->vq.gx * ux;
            uint32_t ua, va, ub, vb;
            e_color *c = crow + x0;
            uint16_t *d = drow + x0;
            slow = R_Z_OUT(z, z + gz * (uint32_t)(n - 1)) != 0;
            r_persp(p, q, uq, vq, &ua, &va);
            while (n > 0) {
                int seg;
                uint32_t du, dv;
                if (n >= R_SEG) {
                    seg = R_SEG;
                    q += p->qx16;
                    uq += p->uqx16;
                    vq += p->vqx16;
                    r_persp(p, q, uq, vq, &ub, &vb);
                    du = (uint32_t)((int32_t)(ub - ua) >> R_SEG_LOG2);
                    dv = (uint32_t)((int32_t)(vb - va) >> R_SEG_LOG2);
                } else {
                    seg = n;
                    q += p->q.gx * (uint32_t)seg;
                    uq += p->uq.gx * (uint32_t)seg;
                    vq += p->vq.gx * (uint32_t)seg;
                    r_persp(p, q, uq, vq, &ub, &vb);
                    du = (uint32_t)(int32_t)(((int64_t)(int32_t)(ub - ua) * r_inv_n[seg]) >> 16);
                    dv = (uint32_t)(int32_t)(((int64_t)(int32_t)(vb - va) * r_inv_n[seg]) >> 16);
                }
                if (E_UNLIKELY(slow))
                    r_span_tex_clamp(c, d, seg, z, gz, ua, va, du, dv, ta);
                else if (ta->key)
                    r_span_tex_key(c, d, seg, z, gz, ua, va, du, dv, ta);
                else
                    r_span_tex(c, d, seg, z, gz, ua, va, du, dv, ta);
                z += gz * (uint32_t)seg;
                c += seg;
                d += seg;
                n -= seg;
                ua = ub;
                va = vb;
            }
        }
        xl += t->sl;
        xr += t->sr;
        zr += p->t.z.gy;
        qr += p->q.gy;
        ur += p->uq.gy;
        vr += p->vq.gy;
        crow += cs;
        drow += E_SCREEN_W;
    }
}

static void r_fill_floor(const e_band *b, const r_trap *t, const e_floor *f, const r_texa *ta)
{
    uint32_t xl = t->xl, xr = t->xr;
    const size_t cs = (size_t)b->stride;
    e_color *crow = b->color + (size_t)(t->j0 - b->y0) * cs;
    uint16_t *drow = b->depth + (size_t)(t->j0 - b->y0) * E_SCREEN_W;
    int j, x0, x1;
    e_span sp;
    for (j = t->j0; j < t->j1; j++) {
        R_ROW_SPAN(xl, xr, x0, x1);
        if (x0 < x1) R_PROF_PX(floor_px, x1 - x0);
        if (x0 < x1 && e_raster_floor_row(f, j, x0, &sp))
            r_span_hz(crow + x0, drow + x0, x1 - x0, sp.invz, sp.u, sp.v, (uint32_t)sp.du,
                      (uint32_t)sp.dv, ta);
        xl += t->sl;
        xr += t->sr;
        crow += cs;
        drow += E_SCREEN_W;
    }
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
        r_plane_make(&t->z, &s, (int64_t)(v0->invz ? v0->invz : 1) << 15,
                     (int64_t)(v1->invz ? v1->invz : 1) << 15,
                     (int64_t)(v2->invz ? v2->invz : 1) << 15);
    }
    t->ok = 1;
#if defined(E_PROFILE_RASTER)
    e_raster_profile.tris++;
#endif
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
    p->t.planes = 2;
    p->t.pad = 0;
    if (!in || !r_edges(&p->t, v0, v1, v2) || !r_setup_make(&s, v0, v1, v2)) return 0;
    r_texp_make(p, &s, v0, v1, v2);
    p->t.ok = 1;
#if defined(E_PROFILE_RASTER)
    e_raster_profile.tris++;
#endif
    R_PROF_ADD(setup_us, t0);
    return 1;
}

void e_raster_draw_flat(const e_band *b, const e_rtri *t, e_color c)
{
    r_trap tz[2];
    int n, k;
    if (!t->ok) return;
    E_ASSERT(t->planes != E_RPREP_EDGES);
    {
        R_PROF_T0(t1);
        n = r_traps(b, t, tz);
        for (k = 0; k < n; k++) r_fill_flat(b, &tz[k], &t->z, c);
        R_PROF_ADD(flat_us, t1);
    }
}

void e_raster_draw_tex(const e_band *b, const e_rtri_tex *t, const e_texture *tex,
                       const e_color *lut)
{
    r_trap tz[2];
    r_texa ta;
    int n, k;
    if (!t->t.ok) return;
    E_ASSERT(t->t.planes == 2);
    {
        R_PROF_T0(t1);
        n = r_traps(b, &t->t, tz);
        if (n > 0) r_texa_make(&ta, tex, lut);
        for (k = 0; k < n; k++) r_fill_tex(b, &tz[k], t, &ta);
        R_PROF_ADD(tex_us, t1);
    }
}

void e_raster_draw_floor(const e_band *b, const e_rtri *t, const e_floor *f,
                         const e_texture *tex, const e_color *lut)
{
    r_trap tz[2];
    r_texa ta;
    int n, k;
    if (f->h == 0 || !t->ok) return;
    {
        R_PROF_T0(t1);
        n = r_traps(b, t, tz);
        if (n > 0) r_texa_make(&ta, tex, lut);
        for (k = 0; k < n; k++) r_fill_floor(b, &tz[k], f, &ta);
        R_PROF_ADD(floor_us, t1);
    }
}

/* ---- guard-band clipping -------------------------------------------------------------- */

#define R_CLIP_MAX 7
E_STATIC_ASSERT(R_CLIP_MAX == E_RASTER_CLIP_MAX, raster_clip_max_matches);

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
    e_rvert pa[R_CLIP_MAX + 1], pb[R_CLIP_MAX + 1];
    int n = 3, k;
    R_PROF_T0(t0);
#if defined(E_PROFILE_RASTER)
    e_raster_profile.clips++;
#endif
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

/* ---- e_raster_tri_*: prepare and draw in one call ------------------------------------- */

enum { R_FLAT, R_TEX, R_FLOOR };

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
    int32_t ymin = v0->y, ymax = v0->y, xmin = v0->x, xmax = v0->x;
    if (v1->y < ymin) ymin = v1->y;
    if (v1->y > ymax) ymax = v1->y;
    if (v2->y < ymin) ymin = v2->y;
    if (v2->y > ymax) ymax = v2->y;
    if (v1->x < xmin) xmin = v1->x;
    if (v1->x > xmax) xmax = v1->x;
    if (v2->x < xmin) xmin = v2->x;
    if (v2->x > xmax) xmax = v2->x;
    /* Rows covered are within [ceil(ymin - 0.5), ceil(ymax - 0.5)), same for columns. */
    if (((ymax + 7) >> 4) <= b->y0 || ((ymin + 7) >> 4) >= b->y0 + b->h) return;
    if (((xmax + 7) >> 4) <= 0 || ((xmin + 7) >> 4) >= E_SCREEN_W) return;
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
    r_job job;
    job.mode = R_FLAT;
    job.color = c;
    job.tex = NULL;
    job.lut = NULL;
    job.floor = NULL;
    r_tri(b, v0, v1, v2, &job);
}

void e_raster_tri_tex(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                      const e_rvert *v2, const e_texture *tex, const e_color *lut)
{
    r_job job;
    job.mode = R_TEX;
    job.color = 0;
    job.tex = tex;
    job.lut = lut;
    job.floor = NULL;
    r_tri(b, v0, v1, v2, &job);
}

void e_raster_tri_floor(const e_band *b, const e_rvert *v0, const e_rvert *v1,
                        const e_rvert *v2, const e_floor *f, const e_texture *tex,
                        const e_color *lut)
{
    r_job job;
    if (f->h == 0) return;
    job.mode = R_FLOOR;
    job.color = 0;
    job.tex = tex;
    job.lut = lut;
    job.floor = f;
    r_tri(b, v0, v1, v2, &job);
}

void e_raster_span_h(const e_band *b, int y, int x0, int x1, const e_span *s,
                     const e_texture *tex, const e_color *lut)
{
    r_texa ta;
    uint32_t u = s->u, v = s->v;
    size_t row;
    if (y < b->y0 || y >= b->y0 + b->h) return;
    if (x0 < 0) {
        /* Advance the texture coordinates to the first visible pixel. */
        u += (uint32_t)s->du * (uint32_t)-x0;
        v += (uint32_t)s->dv * (uint32_t)-x0;
        x0 = 0;
    }
    if (x1 > E_SCREEN_W) x1 = E_SCREEN_W;
    if (x0 >= x1) return;
    r_texa_make(&ta, tex, lut);
    row = (size_t)(y - b->y0);
    r_span_hz(b->color + row * (size_t)b->stride + (size_t)x0,
              b->depth + row * E_SCREEN_W + (size_t)x0, x1 - x0, s->invz, u, v,
              (uint32_t)s->du, (uint32_t)s->dv, &ta);
}

/* ---- horizontal planes -------------------------------------------------- */
/*
 * For the centre of pixel (x, y), let a = (x + 0.5 - cx) / focal and
 * b = (y + 0.5 - cy) / focal. The view ray through it, scaled so that its
 * forward component is 1 (its parameter is then the depth Z), is
 *     d = fwd + a * right - b * up.
 * With no roll (right.y = 0), D(y) = -d.y = -fwd.y + b * up.y depends on the
 * row only and is linear in y. The ray meets the plane y = plane_y at
 * Z = H / D, with H = C.y - plane_y, wherever H * D > 0. There
 *     u = tpu * P.x + u_off = ucam + Z * Su(x, y),
 *     Su(x, y) = tpu * (fwd.x - b * up.x + a * right.x)   (linear in x and y),
 *     du/dx = Z * tpu * right.x / focal,
 * the same for v with the z components, and invz = K / Z = (K / H) * D.
 * Per row: one reciprocal of D, then multiplies.
 */

static int32_t r_sat32(int64_t a)
{
    return a > 0x7FFFFFFF ? 0x7FFFFFFF : a < -0x7FFFFFFF ? -0x7FFFFFFF : (int32_t)a;
}

void e_raster_floor_setup(e_floor *f, const e_floor_cam *cam, e_fx plane_y,
                          e_fx texels_per_unit, e_fx u_off, e_fx v_off)
{
    /* Intermediate values are Q28 (28 fractional bits) on 64 bits. */
    const int64_t one = INT64_C(1) << 28;
    int64_t foc = cam->focal > 0 ? cam->focal : 1;
    int64_t b0 = (((int64_t)E_FX_HALF - cam->cy) * one) / foc; /* b at row 0 */
    int64_t a0 = (((int64_t)E_FX_HALF - cam->cx) * one) / foc; /* a at column 0 */
    int64_t db = (one * E_FX_ONE) / foc;                       /* per pixel */
    int64_t fx = (int64_t)cam->fwd[0] * 4096, fy = (int64_t)cam->fwd[1] * 4096;
    int64_t fz = (int64_t)cam->fwd[2] * 4096;
    int64_t ux = (int64_t)cam->up[0] * 4096, uy = (int64_t)cam->up[1] * 4096;
    int64_t uz = (int64_t)cam->up[2] * 4096;
    int64_t rx = (int64_t)cam->right[0] * 4096, rz = (int64_t)cam->right[2] * 4096;
    int64_t tpu = texels_per_unit;
    int64_t h = (int64_t)cam->pos[1] - plane_y;

    memset(f, 0, sizeof(*f));
    f->h = r_sat32(h);
    f->d0 = r_sat32((-fy + ((b0 * uy) >> 28)) >> (28 - R_FL_D));
    f->dd = r_sat32(((db * uy) >> 28) >> (28 - R_FL_D));
    /* Q28 * tpu (16.16) = Q44, to 12.20: >> 24. */
    f->su0 = r_sat32((tpu * (fx - ((b0 * ux) >> 28) + ((a0 * rx) >> 28))) >> 24);
    f->su1 = r_sat32((tpu * -((db * ux) >> 28)) >> 24);
    f->cu = r_sat32((tpu * ((db * rx) >> 28)) >> 24);
    f->sv0 = r_sat32((tpu * (fz - ((b0 * uz) >> 28) + ((a0 * rz) >> 28))) >> 24);
    f->sv1 = r_sat32((tpu * -((db * uz) >> 28)) >> 24);
    f->cv = r_sat32((tpu * ((db * rz) >> 28)) >> 24);
    f->ucam = (uint32_t)(((tpu * cam->pos[0]) >> 16) + u_off);
    f->vcam = (uint32_t)(((tpu * cam->pos[2]) >> 16) + v_off);
    if (h != 0) {
        int64_t ah = h < 0 ? -h : h;
        f->kh = r_sat32(((int64_t)cam->invz_k << 24) / ah); /* K / |H|, 24.8 */
    }
}

int e_raster_floor_row(const e_floor *f, int y, int x0, e_span *out)
{
    int32_t d = (int32_t)((uint32_t)f->d0 + (uint32_t)f->dd * (uint32_t)y), r, z, su, sv;
    uint32_t ad, ah, iz;
    uint64_t zz;
    int e;
    if (f->h == 0 || (f->h > 0 ? d <= 0 : d >= 0)) return 0;
    ad = (uint32_t)(d < 0 ? -d : d);
    ah = (uint32_t)(f->h < 0 ? -f->h : f->h);
    /* Z = |H| / |D| in 16.16 (H is 16.16, D is 4.28). */
    r = r_rcp(ad, &e);
    zz = ((uint64_t)ah * (uint32_t)r) >> (e - R_FL_D);
    z = zz > 0x7FFFFFFFu ? 0x7FFFFFFF : (int32_t)zz;
    su = (int32_t)((uint32_t)f->su0 + (uint32_t)f->su1 * (uint32_t)y +
                   (uint32_t)f->cu * (uint32_t)x0);
    sv = (int32_t)((uint32_t)f->sv0 + (uint32_t)f->sv1 * (uint32_t)y +
                   (uint32_t)f->cv * (uint32_t)x0);
    /* 16.16 * 12.20 -> >> 20 = 16.16 texels; the high bits wrap, which is fine. */
    out->u = f->ucam + (uint32_t)(((int64_t)z * su) >> R_FL_S);
    out->v = f->vcam + (uint32_t)(((int64_t)z * sv) >> R_FL_S);
    out->du = (int32_t)(((int64_t)z * f->cu) >> R_FL_S);
    out->dv = (int32_t)(((int64_t)z * f->cv) >> R_FL_S);
    /* invz = (K / |H|) * |D|: 24.8 * 4.28 -> >> 36. */
    iz = (uint32_t)(((uint64_t)ad * (uint32_t)f->kh) >> (8 + R_FL_D));
    out->invz = (uint16_t)(iz < 1 ? 1 : iz > 65535 ? 65535 : iz);
    return 1;
}
