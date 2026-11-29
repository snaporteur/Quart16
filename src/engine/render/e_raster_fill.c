/*
 * e_raster_fill.c - drawing into a band: the span loops, the prepared edges
 * clipped to the band's rows, the three fill modes (flat, perspective
 * textured, horizontal plane) and the mapping of the horizontal planes.
 * Everything that runs per band, per row and per pixel is in this file. The
 * conventions are in e_raster.h and e_raster_internal.h.
 */
#include "e_raster_internal.h"

#include <string.h>

#define R_FL_S 20                  /* floor u/v-per-depth coefficients: 12.20 */
#define R_FL_D 28                  /* floor ray component: 4.28 */

/* 65536 / n, for the last (short) segment of a textured span. */
static const uint16_t r_inv_n[R_SEG + 1] = {
    0, 65535, 32768, 21845, 16384, 13107, 10923, 9362, 8192, 7282, 6554, 5958, 5461, 5041,
    4681, 4369, 4096
};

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

/* A texture and its colour row, as the span loops address them. */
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

/* ---- prepared edges clipped to a band -------------------------------------------------- */

/* Rows [j0, j1) of the band, with the left and right edge x (minus half a pixel) at j0. */
typedef struct r_trap {
    int j0, j1;
    uint32_t xl, sl, xr, sr;
} r_trap;

/* x - 0.5 of an edge at row j, 16.16. */
static E_INLINE uint32_t r_edge_at(const e_redge *ed, int j)
{
    return ed->x + ed->s * (uint32_t)(j - ed->j0);
}

/* The value of an attribute plane at the first pixel of row j. */
static E_INLINE uint32_t r_plane_row(const e_rplane *p, int j)
{
    return p->c + p->gy * (uint32_t)j;
}

/* The trapezoid between the long edge a-c of a prepared triangle and its short
 * edge `side`, clipped to the rows [by0, by1): 1 and *t, or 0 when no row is
 * left. */
static E_INLINE int r_trap_make(r_trap *t, const e_rtri *tr, const e_redge *side, int by0,
                                int by1)
{
    int j0 = side->j0 > by0 ? side->j0 : by0;
    int j1 = side->j1 < by1 ? side->j1 : by1;
    uint32_t xa, xb;
    if (j0 >= j1) return 0;
    xa = r_edge_at(&tr->ac, j0);
    xb = r_edge_at(side, j0);
    t->j0 = j0;
    t->j1 = j1;
    if (tr->long_left) {
        t->xl = xa; t->sl = tr->ac.s; t->xr = xb; t->sr = side->s;
    } else {
        t->xl = xb; t->sl = side->s; t->xr = xa; t->sr = tr->ac.s;
    }
    return 1;
}

/* The prepared edges clipped to the rows of band b: the number of trapezoids (0..2)
 * written to t. */
static int r_traps(const e_band *b, const e_rtri *tr, r_trap t[2])
{
    int n, by0 = b->y0, by1 = b->y0 + b->h;

    if (tr->ac.j1 <= by0 || tr->ac.j0 >= by1) return 0;
    n = r_trap_make(&t[0], tr, &tr->am, by0, by1);
    n += r_trap_make(&t[n], tr, &tr->mc, by0, by1);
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

/* ---- drawing prepared triangles -------------------------------------------------------- */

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
    E_ASSERT(t->t.planes == R_PREP_TEX);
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

/* ---- one span of a horizontal plane ---------------------------------------------------- */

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
