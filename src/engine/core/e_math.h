/*
 * e_math.h - fixed-point maths for tinyengine: inline functions (the look-up tables are in
 * e_math.c).
 *
 * Everything here is integer-only: the Casio Graph 90+E (SH4A) has no FPU.
 *
 * Number format
 *   e_fx is signed 16.16 (see e_types.h): range [-32768, 32768), step 2^-16 ~ 1.5e-5.
 *   With 1 unit = 1 m, world coordinates up to +-32 km fit, at ~15 um resolution.
 *
 * Angles
 *   e_angle is uint16_t, 65536 = one turn, so angles wrap for free. e_atan2(y, x) measures
 *   from +X towards +Y, so e_atan2(e_sin(a), e_cos(a)) == a (to the LUT accuracy).
 *   World axes (e_assets.h): right-handed, Y up; e_mat3_rot_y(yaw) with a positive yaw turns
 *   counter-clockwise seen from above, matching the e_types.h yaw convention.
 *
 * Rounding
 *   e_fxmul (e_types.h) truncates towards -inf. Every vector and matrix product in this file
 *   instead accumulates in 64 bits and rounds once to nearest, so the error of a dot product,
 *   a cross product or a matrix row is at most 0.5 LSB on top of the input errors.
 *
 * Overflow (read this before using big numbers)
 *   - e_fxmul(a, b) overflows when |a * b| >= 32768 (e.g. two 200 m values).
 *   - e_vec3_dot: the 64-bit sum is safe for components up to +-26 km, but the e_fx result
 *     overflows when |dot| >= 32768, i.e. as soon as both vectors are longer than ~181 m.
 *     Use e_vec3_dot64 (raw 32.32 in an int64_t) for big vectors.
 *   - e_vec3_cross: same limits as the dot product, per component.
 *   - e_vec3_length is exact for any input; the result saturates at INT32_MAX (32768).
 *   - Rotations preserve length, so e_mat3_mul_vec with a rotation matrix is safe while
 *     |v| < 32768 m (each axis within +-18.9 km when all three are large). Transform
 *     camera-relative or chunk-relative positions to stay far from that.
 *   - e_vec3_add/sub wrap on overflow like plain int32 maths; use the _sat scalar helpers
 *     where an operand can be near the range limits.
 *
 * Rotation precision
 *   A rotation matrix entry is a 16.16 sine/cosine, good to ~1 LSB (1.5e-5). Rotating a
 *   vector of length L therefore has an absolute error of about L * 3e-5: 3 mm at 100 m,
 *   3 cm at 1 km. This is the main reason to rotate camera-relative positions (short draw
 *   distance) rather than absolute world positions.
 *
 * Division
 *   There is no division anywhere in this file. e_recip replaces it (LUT + one Newton step),
 *   and the vector and matrix paths only use multiplies, adds and shifts.
 *
 * Portability
 *   Right shifts of negative values are assumed arithmetic (checked below at compile time);
 *   this holds on every target compiler (gcc / clang for SH4, ARM and the host).
 *   If e_types.h defines E_CLZ32(x) (count leading zeros of a non-zero uint32_t), it is used,
 *   otherwise a portable 5-step fallback is.
 *
 * Flash cost of the LUTs: ~2 KB (sine 1032 B, reciprocal 514 B, atan 516 B), defined once in
 * e_math.c; the linker drops the ones nothing reads.
 */
#ifndef E_MATH_H
#define E_MATH_H

#include <stdint.h>
#include "e_types.h"

E_STATIC_ASSERT((-1 >> 1) == -1, e_math_needs_arithmetic_right_shift);
E_STATIC_ASSERT(E_FX_SHIFT == 16, e_math_assumes_16_16);

/* ------------------------------------------------------------------------------------------ */
/* Constants                                                                                    */
/* ------------------------------------------------------------------------------------------ */

/* E_FX_ONE / HALF / MAX / MIN, E_ANGLE_QUARTER / HALF / 3QUARTER and E_ANGLE_DEG come from
 * e_types.h. */
#define E_FX_PI         ((e_fx)205887)      /* pi in 16.16, rounded */
#define E_ANGLE_EIGHTH  ((e_angle)0x2000u)  /* 45 degrees */

/* ------------------------------------------------------------------------------------------ */
/* Look-up tables (generated offline)                                                           */
/* ------------------------------------------------------------------------------------------ */

/* Defined in e_math.c, with their formulas; read through e_sin, e_recip and e_atan2. */
extern const int32_t e__sin_lut[258];
extern const uint16_t e__recip_lut[257];
extern const uint16_t e__atan_lut[258];

/* ------------------------------------------------------------------------------------------ */
/* Internal helpers                                                                             */
/* ------------------------------------------------------------------------------------------ */

/* Count leading zeros of x; x must not be 0. */
#ifdef E_CLZ32
#define e__clz32(x) ((int)E_CLZ32(x))
#else
static E_INLINE int e__clz32(uint32_t x)
{
    int n = 0;
    if ((x & 0xFFFF0000u) == 0) { n += 16; x <<= 16; }
    if ((x & 0xFF000000u) == 0) { n += 8;  x <<= 8;  }
    if ((x & 0xF0000000u) == 0) { n += 4;  x <<= 4;  }
    if ((x & 0xC0000000u) == 0) { n += 2;  x <<= 2;  }
    if ((x & 0x80000000u) == 0) { n += 1; }
    return n;
}
#endif

/* |x| as an unsigned value; correct for INT32_MIN. */
static E_INLINE uint32_t e__uabs(int32_t x)
{
    return x < 0 ? 0u - (uint32_t)x : (uint32_t)x;
}

/* Round a raw 32.32 (or any Q(n+16)) 64-bit value to 16.16: (v + 0.5 LSB) >> 16. */
static E_INLINE e_fx e__rnd16(int64_t v)
{
    return (e_fx)((v + 0x8000) >> 16);
}

/* Reciprocal of a normalised mantissa: m in [2^31, 2^32) stands for M = m / 2^31 in [1, 2).
 * Returns ~2^62 / m, i.e. 1/M in Q31, in (2^30, 2^31].
 * Method: 257-entry LUT with linear interpolation (relative error < 2^-16), then one
 * Newton-Raphson step y1 = y0 (2 - M y0), which squares the error (< 2^-31), so the result
 * is limited by the final truncations: relative error < 2^-29. */
static E_INLINE uint32_t e__recip_mant(uint32_t m)
{
    uint32_t i = (m >> 23) & 0xFFu;
    int32_t frac = (int32_t)((m >> 7) & 0xFFFFu);
    int32_t a = (int32_t)e__recip_lut[i] + 32768;
    int32_t b = (int32_t)e__recip_lut[i + 1u] + 32768;
    uint32_t y0 = (uint32_t)((a << 8) + (((b - a) * frac) >> 8));   /* Q24 */
    uint64_t e = ((uint64_t)m * y0) >> 25;                             /* M * y0, Q30 */
    uint64_t t = ((uint64_t)2 << 30) - e;                              /* 2 - M * y0, Q30 */
    return (uint32_t)(((uint64_t)y0 * t) >> 23);                       /* Q54 -> Q31 */
}

/* round(sqrt(n * 65536)) for any uint32_t n, using 32-bit operations only (digit by digit,
 * 2 input bits per step, leading zero pairs skipped). Result <= 2^24. */
static E_INLINE uint32_t e__usqrt16(uint32_t n)
{
    uint32_t rem = 0, root = 0;
    int i;
    if (n == 0) return 0;
    i = e__clz32(n) >> 1;
    n <<= 2 * i;
    for (; i < 24; ++i) {
        rem = (rem << 2) | (n >> 30);
        n <<= 2;
        root <<= 1;
        if (rem >= (root << 1) + 1u) {
            rem -= (root << 1) + 1u;
            root += 1u;
        }
    }
    if (rem > root) root += 1u;     /* round to nearest: n - r^2 > r  <=>  n > (r + 1/2)^2 */
    return root;
}

/* ------------------------------------------------------------------------------------------ */
/* Scalar fixed point                                                                           */
/* ------------------------------------------------------------------------------------------ */

/* a * b rounded to nearest (e_fxmul truncates). Error <= 0.5 LSB. No overflow check. */
static E_INLINE e_fx e_fxmul_round(e_fx a, e_fx b)
{
    return e__rnd16((int64_t)a * b);
}

/* a * b truncated like e_fxmul, saturated to [E_FX_MIN, E_FX_MAX]. */
static E_INLINE e_fx e_fxmul_sat(e_fx a, e_fx b)
{
    int64_t r = ((int64_t)a * b) >> 16;
    if (r > INT32_MAX) return INT32_MAX;
    if (r < INT32_MIN) return INT32_MIN;
    return (e_fx)r;
}

/* Saturating a + b. */
static E_INLINE e_fx e_fxadd_sat(e_fx a, e_fx b)
{
    int64_t r = (int64_t)a + b;
    if (r > INT32_MAX) return INT32_MAX;
    if (r < INT32_MIN) return INT32_MIN;
    return (e_fx)r;
}

/* Saturating a - b. */
static E_INLINE e_fx e_fxsub_sat(e_fx a, e_fx b)
{
    int64_t r = (int64_t)a - b;
    if (r > INT32_MAX) return INT32_MAX;
    if (r < INT32_MIN) return INT32_MIN;
    return (e_fx)r;
}

/* Clamp a 32-bit integer to the int16_t range (vertex and depth packing). */
static E_INLINE int16_t e_sat_i16(int32_t x)
{
    if (x > INT16_MAX) return INT16_MAX;
    if (x < INT16_MIN) return INT16_MIN;
    return (int16_t)x;
}

/* |x|; e_fxabs(E_FX_MIN) saturates to E_FX_MAX instead of overflowing. */
static E_INLINE e_fx e_fxabs(e_fx x)
{
    if (x >= 0) return x;
    return x == INT32_MIN ? INT32_MAX : -x;
}

static E_INLINE e_fx e_fxmin(e_fx a, e_fx b) { return a < b ? a : b; }
static E_INLINE e_fx e_fxmax(e_fx a, e_fx b) { return a > b ? a : b; }

/* Clamp x to [lo, hi]; lo <= hi is the caller's job. */
static E_INLINE e_fx e_fxclamp(e_fx x, e_fx lo, e_fx hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

/* Largest integer <= x. Exact for the whole range. */
static E_INLINE int32_t e_fxfloor(e_fx x) { return x >> 16; }

/* Smallest integer >= x. Exact for the whole range (e_fxceil(E_FX_MAX) == 32768). */
static E_INLINE int32_t e_fxceil(e_fx x) { return (int32_t)(((int64_t)x + 0xFFFF) >> 16); }

/* Nearest integer, halves rounded up (towards +inf). Exact for the whole range. */
static E_INLINE int32_t e_fxround(e_fx x) { return (int32_t)(((int64_t)x + 0x8000) >> 16); }

/* Fractional part in [0, 1): x - floor(x). */
static E_INLINE e_fx e_fxfrac(e_fx x) { return x & 0xFFFF; }

/* a + (b - a) * t, t = 0..E_FX_ONE (other t extrapolate). The difference is taken in 64 bits,
 * so a and b may be anywhere in the range. Truncated, error < 1 LSB. */
static E_INLINE e_fx e_fxlerp(e_fx a, e_fx b, e_fx t)
{
    return (e_fx)(a + ((((int64_t)b - a) * t) >> 16));
}

/* floor(sqrt(x)) for a 32-bit integer. Exact. 16 iterations at most. */
static E_INLINE uint32_t e_isqrt32(uint32_t x)
{
    uint32_t res = 0, bit;
    if (x == 0) return 0;
    bit = (uint32_t)1 << ((31 - e__clz32(x)) & ~1);
    while (bit) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

/* floor(sqrt(x)) for a 64-bit integer. Exact. Uses e_isqrt32 when x < 2^32, otherwise up to
 * 32 iterations of 64-bit adds and shifts (no multiply). */
static E_INLINE uint32_t e_isqrt64(uint64_t x)
{
    uint64_t res = 0, bit;
    uint32_t hi = (uint32_t)(x >> 32);
    if (hi == 0) return e_isqrt32((uint32_t)x);
    bit = (uint64_t)1 << ((63 - e__clz32(hi)) & ~1);
    while (bit) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

/* sqrt(x) in 16.16, rounded to nearest: error <= 0.5 LSB. x <= 0 returns 0.
 * 32-bit operations only, at most 24 iterations. */
static E_INLINE e_fx e_fxsqrt(e_fx x)
{
    return x <= 0 ? 0 : (e_fx)e__usqrt16((uint32_t)x);
}

/* 1 / x in 16.16, without a division: leading-zero normalisation, 257-entry LUT with linear
 * interpolation, one Newton step.
 * Accuracy: relative error < 2^-29 before the final rounding, so the result is correctly
 * rounded except right at ties: measured max error 0.5002 LSB (tests/test_math.c).
 * Cost: ~5 multiplies (3 of them 32x32->64), no loop when E_CLZ32 is available.
 * Saturation: |x| <= 2 LSB (0, +-1/65536, +-2/65536) and 0 return +-E_FX_MAX
 * (e_recip(0) == E_FX_MAX). */
static E_INLINE e_fx e_recip(e_fx x)
{
    uint32_t ux = e__uabs(x);
    uint32_t y;
    uint64_t r;
    int n, sh;
    if (ux <= 2u) return x < 0 ? -INT32_MAX : INT32_MAX;
    n = e__clz32(ux);                       /* ux >= 3, so n <= 30 */
    y = e__recip_mant(ux << n);             /* 2^62 / (ux << n) */
    sh = 30 - n;                            /* 2^32 / ux = y >> (30 - n) */
    r = sh ? ((uint64_t)y + ((uint64_t)1 << (sh - 1))) >> sh : (uint64_t)y;
    if (r > INT32_MAX) r = INT32_MAX;
    return x < 0 ? -(e_fx)r : (e_fx)r;
}

/* ------------------------------------------------------------------------------------------ */
/* Angles                                                                                       */
/* ------------------------------------------------------------------------------------------ */

/* sin(a) in 16.16, from a Q30 quarter-wave LUT (1024 steps per turn) with linear
 * interpolation, rounded once to 16.16. Interpolation error <= +-0.16 LSB plus the final
 * rounding: max error 0.66 LSB (1.0e-5) over all 65536 angles.
 * Exact at the axes: e_sin(0) == 0, e_sin(E_ANGLE_QUARTER) == E_FX_ONE; e_sin(-a) == -e_sin(a). */
static E_INLINE e_fx e_sin(e_angle a)
{
    uint32_t p = (uint32_t)a & 0x3FFFu;
    int32_t i, f, v;
    if (a & 0x4000u) p = 0x4000u - p;       /* 2nd and 4th quarters mirror the 1st */
    i = (int32_t)(p >> 6);
    f = (int32_t)(p & 63u);
    /* step between nodes < 6.6e6, times f < 64: fits int32 */
    v = e__sin_lut[i] + (((e__sin_lut[i + 1] - e__sin_lut[i]) * f) >> 6);
    v = (v + (1 << 13)) >> 14;              /* Q30 -> Q16, rounded */
    return (a & 0x8000u) ? -v : v;          /* 2nd half turn is negative */
}

/* cos(a) = sin(a + 90 deg). Same accuracy as e_sin. */
static E_INLINE e_fx e_cos(e_angle a)
{
    return e_sin((e_angle)(a + 0x4000u));
}

/* Angle of the vector (x, y): 0 along +X, 16384 along +Y, like atan2(y, x).
 * Octant reduction, ratio min/max through the reciprocal mantissa (no division), then a
 * 257-entry atan LUT with linear interpolation. Error <= 1 angle unit (9.6e-5 rad,
 * 0.0055 deg) for any input, including the full e_fx range. e_atan2(0, 0) == 0. */
static E_INLINE e_angle e_atan2(e_fx y, e_fx x)
{
    uint32_t ax = e__uabs(x), ay = e__uabs(y);
    uint32_t lo, hi, t, i, f;
    int32_t a;
    int n;
    if ((ax | ay) == 0) return 0;
    if (ay <= ax) { lo = ay; hi = ax; } else { lo = ax; hi = ay; }
    n = e__clz32(hi);
    /* t = lo / hi in Q16 = (lo << n) * (2^62 / (hi << n)) >> 46, rounded */
    t = (uint32_t)(((uint64_t)(lo << n) * e__recip_mant(hi << n) + ((uint64_t)1 << 45)) >> 46);
    if (t > 65536u) t = 65536u;
    i = t >> 8;
    f = t & 0xFFu;
    a = (int32_t)e__atan_lut[i]
      + ((((int32_t)e__atan_lut[i + 1u] - (int32_t)e__atan_lut[i]) * (int32_t)f + 128) >> 8);
    if (ay > ax) a = 16384 - a;             /* octant 1: atan(y/x) = 90 deg - atan(x/y) */
    if (x < 0) a = 32768 - a;               /* left half-plane */
    if (y < 0) a = 65536 - a;               /* lower half-plane (wraps to 0 for a == 0) */
    return (e_angle)a;
}

/* ------------------------------------------------------------------------------------------ */
/* 2D vectors                                                                                   */
/* ------------------------------------------------------------------------------------------ */

typedef struct { e_fx x, y; } e_vec2;

static E_INLINE e_vec2 e_v2(e_fx x, e_fx y)
{
    e_vec2 r;
    r.x = x; r.y = y;
    return r;
}

static E_INLINE e_vec2 e_vec2_add(e_vec2 a, e_vec2 b) { return e_v2(a.x + b.x, a.y + b.y); }
static E_INLINE e_vec2 e_vec2_sub(e_vec2 a, e_vec2 b) { return e_v2(a.x - b.x, a.y - b.y); }
static E_INLINE e_vec2 e_vec2_neg(e_vec2 a) { return e_v2(-a.x, -a.y); }

/* v * s, rounded per component (<= 0.5 LSB). */
static E_INLINE e_vec2 e_vec2_scale(e_vec2 v, e_fx s)
{
    return e_v2(e_fxmul_round(v.x, s), e_fxmul_round(v.y, s));
}

/* Raw 32.32 dot product in an int64_t. Never overflows, except for the single case
 * (E_FX_MIN, E_FX_MIN) . (E_FX_MIN, E_FX_MIN) = 2^63. */
static E_INLINE int64_t e_vec2_dot64(e_vec2 a, e_vec2 b)
{
    return (int64_t)a.x * b.x + (int64_t)a.y * b.y;
}

/* Dot product, 64-bit accumulation, one rounding (<= 0.5 LSB). Overflows when |dot| >= 32768. */
static E_INLINE e_fx e_vec2_dot(e_vec2 a, e_vec2 b) { return e__rnd16(e_vec2_dot64(a, b)); }

/* 2D cross product (perp-dot) a.x * b.y - a.y * b.x: > 0 when b is counter-clockwise of a. */
static E_INLINE e_fx e_vec2_cross(e_vec2 a, e_vec2 b)
{
    return e__rnd16((int64_t)a.x * b.y - (int64_t)a.y * b.x);
}

/* |v|, correctly rounded for every input (exact 64-bit square sum, rounded integer sqrt).
 * Saturates at E_FX_MAX. */
static E_INLINE e_fx e_vec2_length(e_vec2 v)
{
    uint64_t s = (uint64_t)((int64_t)v.x * v.x) + (uint64_t)((int64_t)v.y * v.y);
    uint64_t r = e_isqrt64(s);
    if (s - r * r > r) r += 1u;
    return r > INT32_MAX ? INT32_MAX : (e_fx)r;
}

/* Linear interpolation per component, see e_fxlerp. */
static E_INLINE e_vec2 e_vec2_lerp(e_vec2 a, e_vec2 b, e_fx t)
{
    return e_v2(e_fxlerp(a.x, b.x, t), e_fxlerp(a.y, b.y, t));
}

/* ------------------------------------------------------------------------------------------ */
/* 3D vectors                                                                                   */
/* ------------------------------------------------------------------------------------------ */

typedef struct { e_fx x, y, z; } e_vec3;

static E_INLINE e_vec3 e_v3(e_fx x, e_fx y, e_fx z)
{
    e_vec3 r;
    r.x = x; r.y = y; r.z = z;
    return r;
}

static E_INLINE e_vec3 e_vec3_add(e_vec3 a, e_vec3 b) { return e_v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static E_INLINE e_vec3 e_vec3_sub(e_vec3 a, e_vec3 b) { return e_v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static E_INLINE e_vec3 e_vec3_neg(e_vec3 a) { return e_v3(-a.x, -a.y, -a.z); }

/* v * s, rounded per component (<= 0.5 LSB). */
static E_INLINE e_vec3 e_vec3_scale(e_vec3 v, e_fx s)
{
    return e_v3(e_fxmul_round(v.x, s), e_fxmul_round(v.y, s), e_fxmul_round(v.z, s));
}

/* Raw 32.32 dot product in an int64_t. Safe while every component is within +-26754
 * (3 * 2^61.4 < 2^63), i.e. for any world coordinate up to +-26 km. */
static E_INLINE int64_t e_vec3_dot64(e_vec3 a, e_vec3 b)
{
    return (int64_t)a.x * b.x + (int64_t)a.y * b.y + (int64_t)a.z * b.z;
}

/* Dot product, 64-bit accumulation, one rounding (<= 0.5 LSB). Overflows when |dot| >= 32768. */
static E_INLINE e_fx e_vec3_dot(e_vec3 a, e_vec3 b) { return e__rnd16(e_vec3_dot64(a, b)); }

/* Cross product a x b (right-handed), 64-bit per component, one rounding (<= 0.5 LSB).
 * A component overflows when it reaches 32768. */
static E_INLINE e_vec3 e_vec3_cross(e_vec3 a, e_vec3 b)
{
    return e_v3(e__rnd16((int64_t)a.y * b.z - (int64_t)a.z * b.y),
                e__rnd16((int64_t)a.z * b.x - (int64_t)a.x * b.z),
                e__rnd16((int64_t)a.x * b.y - (int64_t)a.y * b.x));
}

/* |v|, correctly rounded for every input (exact 64-bit square sum, rounded integer sqrt).
 * Saturates at E_FX_MAX. Cost: 3 multiplies + an up-to-32-step 64-bit sqrt. */
static E_INLINE e_fx e_vec3_length(e_vec3 v)
{
    uint64_t s = (uint64_t)((int64_t)v.x * v.x) + (uint64_t)((int64_t)v.y * v.y)
               + (uint64_t)((int64_t)v.z * v.z);
    uint64_t r = e_isqrt64(s);
    if (s - r * r > r) r += 1u;
    return r > INT32_MAX ? INT32_MAX : (e_fx)r;
}

/* Scale up to 3 components so that the largest magnitude m lands in [2^22, 2^23], exactly
 * for small vectors (left shift) and rounded for big ones (right shift by up to 9 bits).
 * Then normalise with a 32-bit sqrt and the reciprocal mantissa. Internal. */
static E_INLINE void e__normalize(const e_fx *in, e_fx *out, int count)
{
    int64_t c[3];
    uint32_t m = 0, l;
    uint64_t s = 0;
    int k, sh, n;
    int64_t y;
    for (k = 0; k < count; ++k) {
        uint32_t u = e__uabs(in[k]);
        if (u > m) m = u;
    }
    if (m == 0) {
        for (k = 0; k < count; ++k) out[k] = 0;
        return;
    }
    sh = e__clz32(m) - 9;                   /* m << sh in [2^22, 2^23) */
    for (k = 0; k < count; ++k) {
        if (sh >= 0) c[k] = (int64_t)in[k] * ((int64_t)1 << sh);
        else         c[k] = ((int64_t)in[k] + ((int64_t)1 << (-sh - 1))) >> -sh;
        s += (uint64_t)(c[k] * c[k]);       /* < 3 * 2^46 */
    }
    l = e__usqrt16((uint32_t)(s >> 16));    /* ~ sqrt(s), in [2^22, 2^24) */
    n = e__clz32(l);
    y = (int64_t)e__recip_mant(l << n);     /* 2^62 / (l << n) */
    /* c / l in Q16 = c * 2^16 * 2^n * y / 2^62 = (c * y) >> (46 - n), rounded */
    for (k = 0; k < count; ++k)
        out[k] = (e_fx)((c[k] * y + ((int64_t)1 << (45 - n))) >> (46 - n));
}

/* v / |v|, no division. Accurate to ~1 LSB per component for any non-zero input, from
 * 1 LSB long up to the full e_fx range (pre-scaling keeps ~23 significant bits).
 * The zero vector returns the zero vector. */
static E_INLINE e_vec3 e_vec3_normalize(e_vec3 v)
{
    e_fx in[3], out[3];
    in[0] = v.x; in[1] = v.y; in[2] = v.z;
    e__normalize(in, out, 3);
    return e_v3(out[0], out[1], out[2]);
}

/* Linear interpolation per component, see e_fxlerp. */
static E_INLINE e_vec3 e_vec3_lerp(e_vec3 a, e_vec3 b, e_fx t)
{
    return e_v3(e_fxlerp(a.x, b.x, t), e_fxlerp(a.y, b.y, t), e_fxlerp(a.z, b.z, t));
}

/* 2D normalize, same method and accuracy as e_vec3_normalize. */
static E_INLINE e_vec2 e_vec2_normalize(e_vec2 v)
{
    e_fx in[2], out[2];
    in[0] = v.x; in[1] = v.y;
    e__normalize(in, out, 2);
    return e_v2(out[0], out[1]);
}

/* ------------------------------------------------------------------------------------------ */
/* 3x3 matrices                                                                                 */
/* ------------------------------------------------------------------------------------------ */

/* Row-major, column-vector convention: v' = M v, with v'[i] = sum_j m[i][j] v[j].
 * Composition: (A B) v = A (B v), i.e. B is applied first.
 * Matrices are passed by const pointer (36 bytes) and returned by value. */
typedef struct { e_fx m[3][3]; } e_mat3;

static E_INLINE e_mat3 e_mat3_identity(void)
{
    e_mat3 r;
    r.m[0][0] = E_FX_ONE; r.m[0][1] = 0;        r.m[0][2] = 0;
    r.m[1][0] = 0;        r.m[1][1] = E_FX_ONE; r.m[1][2] = 0;
    r.m[2][0] = 0;        r.m[2][1] = 0;        r.m[2][2] = E_FX_ONE;
    return r;
}

/* Right-handed rotations by a about one axis (counter-clockwise looking down the axis).
 * Entries are e_sin / e_cos values, each within ~1 LSB. */
static E_INLINE e_mat3 e_mat3_rot_x(e_angle a)
{
    e_fx s = e_sin(a), c = e_cos(a);
    e_mat3 r = e_mat3_identity();
    r.m[1][1] = c; r.m[1][2] = -s;
    r.m[2][1] = s; r.m[2][2] = c;
    return r;
}

static E_INLINE e_mat3 e_mat3_rot_y(e_angle a)
{
    e_fx s = e_sin(a), c = e_cos(a);
    e_mat3 r = e_mat3_identity();
    r.m[0][0] = c;  r.m[0][2] = s;
    r.m[2][0] = -s; r.m[2][2] = c;
    return r;
}

static E_INLINE e_mat3 e_mat3_rot_z(e_angle a)
{
    e_fx s = e_sin(a), c = e_cos(a);
    e_mat3 r = e_mat3_identity();
    r.m[0][0] = c; r.m[0][1] = -s;
    r.m[1][0] = s; r.m[1][1] = c;
    return r;
}

/* Camera-style orientation with Y up: R = Ry(yaw) * Rx(pitch). Built directly (4 sin/cos,
 * 4 rounded products), so each entry is within ~2 LSB. No roll: the engine's camera has none,
 * which keeps horizontal planes at constant depth per screen row. */
static E_INLINE e_mat3 e_mat3_yaw_pitch(e_angle yaw, e_angle pitch)
{
    e_fx sy = e_sin(yaw), cy = e_cos(yaw), sp = e_sin(pitch), cp = e_cos(pitch);
    e_mat3 r;
    r.m[0][0] = cy;  r.m[0][1] = e_fxmul_round(sy, sp); r.m[0][2] = e_fxmul_round(sy, cp);
    r.m[1][0] = 0;   r.m[1][1] = cp;                    r.m[1][2] = -sp;
    r.m[2][0] = -sy; r.m[2][1] = e_fxmul_round(cy, sp); r.m[2][2] = e_fxmul_round(cy, cp);
    return r;
}

/* Full orientation with Y up: R = Ry(yaw) * Rx(pitch) * Rz(roll). Each entry within ~3 LSB. */
static E_INLINE e_mat3 e_mat3_yaw_pitch_roll(e_angle yaw, e_angle pitch, e_angle roll)
{
    e_fx sy = e_sin(yaw), cy = e_cos(yaw), sp = e_sin(pitch), cp = e_cos(pitch);
    e_fx sr = e_sin(roll), cr = e_cos(roll);
    e_fx sysp = e_fxmul_round(sy, sp), cysp = e_fxmul_round(cy, sp);
    e_mat3 r;
    r.m[0][0] = e__rnd16((int64_t)cy * cr + (int64_t)sysp * sr);
    r.m[0][1] = e__rnd16((int64_t)sysp * cr - (int64_t)cy * sr);
    r.m[0][2] = e_fxmul_round(sy, cp);
    r.m[1][0] = e_fxmul_round(cp, sr);
    r.m[1][1] = e_fxmul_round(cp, cr);
    r.m[1][2] = -sp;
    r.m[2][0] = e__rnd16((int64_t)cysp * sr - (int64_t)sy * cr);
    r.m[2][1] = e__rnd16((int64_t)sy * sr + (int64_t)cysp * cr);
    r.m[2][2] = e_fxmul_round(cy, cp);
    return r;
}

/* M v: 3 multiplies per row in 64 bits, one rounding per component (<= 0.5 LSB on top of
 * the matrix error times |v|). See the overflow notes at the top of the file. */
static E_INLINE e_vec3 e_mat3_mul_vec(const e_mat3 *m, e_vec3 v)
{
    return e_v3(e__rnd16((int64_t)m->m[0][0] * v.x + (int64_t)m->m[0][1] * v.y + (int64_t)m->m[0][2] * v.z),
                e__rnd16((int64_t)m->m[1][0] * v.x + (int64_t)m->m[1][1] * v.y + (int64_t)m->m[1][2] * v.z),
                e__rnd16((int64_t)m->m[2][0] * v.x + (int64_t)m->m[2][1] * v.y + (int64_t)m->m[2][2] * v.z));
}

/* M^T v, without building the transpose (the inverse of a rotation). Same accuracy. */
static E_INLINE e_vec3 e_mat3_mul_vec_t(const e_mat3 *m, e_vec3 v)
{
    return e_v3(e__rnd16((int64_t)m->m[0][0] * v.x + (int64_t)m->m[1][0] * v.y + (int64_t)m->m[2][0] * v.z),
                e__rnd16((int64_t)m->m[0][1] * v.x + (int64_t)m->m[1][1] * v.y + (int64_t)m->m[2][1] * v.z),
                e__rnd16((int64_t)m->m[0][2] * v.x + (int64_t)m->m[1][2] * v.y + (int64_t)m->m[2][2] * v.z));
}

/* A B: 27 multiplies, 64-bit accumulation, one rounding per entry (<= 0.5 LSB). */
static E_INLINE e_mat3 e_mat3_mul(const e_mat3 *a, const e_mat3 *b)
{
    e_mat3 r;
    int i, j;
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j)
            r.m[i][j] = e__rnd16((int64_t)a->m[i][0] * b->m[0][j]
                               + (int64_t)a->m[i][1] * b->m[1][j]
                               + (int64_t)a->m[i][2] * b->m[2][j]);
    return r;
}

static E_INLINE e_mat3 e_mat3_transpose(const e_mat3 *m)
{
    e_mat3 r;
    int i, j;
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j)
            r.m[i][j] = m->m[j][i];
    return r;
}

/* ------------------------------------------------------------------------------------------ */
/* Rigid transforms                                                                             */
/* ------------------------------------------------------------------------------------------ */

/* p' = r p + t. Meant for rotations (rigid motion), though apply works for any matrix. */
typedef struct { e_mat3 r; e_vec3 t; } e_xform;

static E_INLINE e_xform e_xform_identity(void)
{
    e_xform x;
    x.r = e_mat3_identity();
    x.t = e_v3(0, 0, 0);
    return x;
}

static E_INLINE e_xform e_xform_make(const e_mat3 *r, e_vec3 t)
{
    e_xform x;
    x.r = *r;
    x.t = t;
    return x;
}

/* Transform a point: r p + t. */
static E_INLINE e_vec3 e_xform_apply(const e_xform *x, e_vec3 p)
{
    return e_vec3_add(e_mat3_mul_vec(&x->r, p), x->t);
}

/* Transform a direction (no translation): r d. */
static E_INLINE e_vec3 e_xform_apply_dir(const e_xform *x, e_vec3 d)
{
    return e_mat3_mul_vec(&x->r, d);
}

/* Composition a * b: applies b first, then a. r = a.r b.r, t = a.r b.t + a.t. */
static E_INLINE e_xform e_xform_mul(const e_xform *a, const e_xform *b)
{
    e_xform x;
    x.r = e_mat3_mul(&a->r, &b->r);
    x.t = e_vec3_add(e_mat3_mul_vec(&a->r, b->t), a->t);
    return x;
}

/* Inverse of a rigid transform (r must be a rotation): r' = r^T, t' = -(r^T t).
 * Exact transpose; t' has <= 0.5 LSB rounding plus the rotation error times |t|.
 * Typical use: world-to-view from the camera's view-to-world transform. */
static E_INLINE e_xform e_xform_inverse_rigid(const e_xform *x)
{
    e_xform r;
    r.r = e_mat3_transpose(&x->r);
    r.t = e_vec3_neg(e_mat3_mul_vec_t(&x->r, x->t));
    return r;
}

#endif /* E_MATH_H */
