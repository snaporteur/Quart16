/*
 * e_raster_internal.h - what the rasterizer's modules share: constants, the
 * reciprocals and the optional profile. Included by e_raster*.c only; the
 * public interface is e_raster.h.
 *
 *   e_raster.c        band clears and the immediate entry points e_raster_tri_*
 *   e_raster_setup.c  triangle setup: sorted edges and attribute planes
 *   e_raster_fill.c   drawing: band clipping of the edges, spans, floor planes
 *   e_raster_clip.c   the guard-band clipper
 *
 * How a triangle is drawn
 *   - Edges are walked top to bottom in 16.16 pixels. An edge's x at row j is
 *     x(j0) + slope * (j - j0), where j0 is the edge's own first row and both
 *     values depend only on the edge's two endpoints. Neighbouring triangles
 *     therefore compute the same x on a shared edge, and a band that starts in
 *     the middle of a triangle gets the same x as a band that starts at its top
 *     (integer stepping is exact).
 *   - The pixels of row j are [ceil(xl - 0.5), ceil(xr - 0.5)): left edge
 *     inclusive, right edge exclusive, and the rows of an edge are
 *     [ceil(y0 - 0.5), ceil(y1 - 0.5)): top inclusive, bottom exclusive. That is
 *     the top-left rule.
 *   - Attributes are planes over pixel indices: A(i, j) = c + gx*i + gy*j, in
 *     unsigned modular arithmetic. Only the values at covered pixels must fit;
 *     intermediate terms may wrap. The first row of a trapezoid evaluates its
 *     start with one multiply and the next ones add gy, which is exact in
 *     modular arithmetic: a band never depends on the bands above it.
 *   - Divisions are reciprocals from the e_math.h LUT with one Newton step
 *     (~29 bits): a few per triangle, one per row of a horizontal plane, one per
 *     16 pixels of a textured span.
 *
 * Fixed-point formats
 *   28.4   vertex x, y               16.16  edge x and slope (pixels), u, v (texels)
 *   16.15  depth plane (invz << 15)  4.28   floor ray component
 */
#ifndef E_RASTER_INTERNAL_H
#define E_RASTER_INTERNAL_H

#include "e_raster.h"
#include "e_math.h"

/* Signed right shifts must be arithmetic (true for every compiler we target). */
E_STATIC_ASSERT((-1 >> 1) == -1, raster_arith_shift);
E_STATIC_ASSERT(((int64_t)-1 >> 1) == -1, raster_arith_shift64);
E_STATIC_ASSERT(E_SCREEN_W <= 2048 && E_SCREEN_H <= 2048, raster_screen_fits);
/* Guard band in 28.4: coordinate deltas stay below 2^15, so dx << 16 fits in 32 bits. */
#define R_GUARD (E_RASTER_GUARD * 16)
E_STATIC_ASSERT(2 * R_GUARD < 32768, raster_guard_fits);

#define R_SEG_LOG2 4               /* perspective correction every 16 pixels */
#define R_SEG (1 << R_SEG_LOG2)

/* e_rtri.planes of a textured preparation (besides E_RPREP_*). */
#define R_PREP_TEX 2

/* A vertex depth as the planes use it: invz 0 is read as 1. */
static E_INLINE int32_t r_invz(const e_rvert *v)
{
    return v->invz ? v->invz : 1;
}

/* ---- reciprocals ---------------------------------------------------------------------- */
/*
 * The rasterizer needs reciprocals as a mantissa and an exponent (1/d = r * 2^-e), not in
 * 16.16: its divisors range from a few units to 2^31 and the results feed 64-bit products
 * with their own scaling. So it uses the normalised-mantissa core of e_recip (e_math.h:
 * 257-entry LUT, linear interpolation, one Newton step, relative error < 2^-29) rather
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

/* ---- optional profile (E_PROFILE_RASTER, e_raster.h) ---------------------------------- */

#if defined(E_PROFILE_RASTER)
#  include "e_engine.h"   /* e_platform_time_us */
#  define R_PROF_T0(t) uint32_t t = e_platform_time_us()
#  define R_PROF_ADD(field, t) (e_raster_profile.field += e_platform_time_us() - (t))
#  define R_PROF_PX(field, n) (e_raster_profile.field += (uint32_t)(n))
#  define R_PROF_COUNT(field) (e_raster_profile.field++)
#else
#  define R_PROF_T0(t) ((void)0)
#  define R_PROF_ADD(field, t) ((void)0)
#  define R_PROF_PX(field, n) ((void)0)
#  define R_PROF_COUNT(field) ((void)0)
#endif

#endif /* E_RASTER_INTERNAL_H */
