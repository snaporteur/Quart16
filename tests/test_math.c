/*
 * test_math.c - accuracy and edge-case tests for src/engine/core/e_math.h (host only).
 *
 * Uses tests/e_test.h (run `./build/test_math trig` to run one group). Each group prints the
 * accuracy it measured. Floats are allowed in tests; the double-precision references are
 * computed here without <math.h> so the test needs no libm on any host.
 */
#include <stdio.h>
#include <stdint.h>
#include "e_test.h"
#include "e_math.h"

/* Checks a measured error against its documented limit (the framework prints both). */
#define CHECK_LE(val, max, what) E_CHECK_NEAR(val, 0, max)

/* Stop a long sweep early once it has clearly failed, to keep the log readable. */
static int too_many_failures(void) { return e_test_g.check_failures > 20; }

#define REPORT(what, val, unit) printf("  %-44s %10.4f %s\n", what, (double)(val), unit)

/* ------------------------------------------------------------------------------------------ */
/* Double-precision references (no libm)                                                        */
/* ------------------------------------------------------------------------------------------ */

static const double PI = 3.14159265358979323846;

static double d_abs(double x) { return x < 0 ? -x : x; }

static double ref_sqrt(double x)
{
    double r;
    int i;
    if (x <= 0) return 0;
    r = x > 1 ? x : 1;
    for (i = 0; i < 200; ++i) {
        double n = 0.5 * (r + x / r);
        if (n == r) break;
        r = n;
    }
    return r;
}

static double ref_sin(double x)
{
    double term, sum, x2;
    int k;
    while (x > PI) x -= 2 * PI;
    while (x < -PI) x += 2 * PI;
    x2 = x * x;
    term = x;
    sum = x;
    for (k = 1; k < 30; ++k) {
        term *= -x2 / ((2.0 * k) * (2.0 * k + 1));
        sum += term;
    }
    return sum;
}

static double ref_cos(double x) { return ref_sin(x + PI / 2); }

/* atan for |x| <= 1 after halving the argument twice: atan(x) = 2 atan(x / (1 + sqrt(1 + x^2))). */
static double ref_atan(double x)
{
    double sum, term, x2;
    int k, halvings = 0;
    while (d_abs(x) > 0.1) {
        x = x / (1 + ref_sqrt(1 + x * x));
        ++halvings;
    }
    x2 = x * x;
    term = x;
    sum = x;
    for (k = 1; k < 40; ++k) {
        term *= -x2;
        sum += term / (2 * k + 1);
    }
    return sum * (double)(1 << halvings);
}

static double ref_atan2(double y, double x)
{
    if (x > 0) return ref_atan(y / x);
    if (x < 0) return y >= 0 ? ref_atan(y / x) + PI : ref_atan(y / x) - PI;
    if (y > 0) return PI / 2;
    if (y < 0) return -PI / 2;
    return 0;
}

static double fx2d(e_fx x) { return (double)x / 65536.0; }

static e_fx d2fx(double x)
{
    double r = x * 65536.0;
    return (e_fx)(r < 0 ? r - 0.5 : r + 0.5);
}

/* Deterministic PRNG (xorshift32). */
static uint32_t g_rng = 0x12345678u;
static uint32_t rnd32(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

/* Random e_fx with a log-uniform magnitude (all bit lengths equally likely) and random sign. */
static e_fx rnd_fx_log(void)
{
    int bits = (int)(rnd32() % 31u) + 1;            /* 1..31 */
    uint32_t v = rnd32() & (((uint32_t)1 << bits) - 1u);
    v |= (uint32_t)1 << (bits - 1);
    return (rnd32() & 1u) ? -(e_fx)v : (e_fx)v;
}

/* Random e_fx in [-lim, lim] (lim in units). */
static e_fx rnd_fx_range(int32_t lim)
{
    int64_t span = (int64_t)lim * 2 * 65536 + 1;
    return (e_fx)((int64_t)(((uint64_t)rnd32() << 32 | rnd32()) % (uint64_t)span) - (int64_t)lim * 65536);
}

/* Smallest signed difference of two angles in e_angle units. */
static int angle_diff(e_angle a, e_angle b)
{
    int d = (int)a - (int)b;
    if (d > 32768) d -= 65536;
    if (d < -32768) d += 65536;
    return d < 0 ? -d : d;
}

/* ------------------------------------------------------------------------------------------ */
/* Scalars                                                                                      */
/* ------------------------------------------------------------------------------------------ */

E_TEST(scalar)
{
    int i;

    /* rounding multiply */
    E_CHECK_EQ_INT(e_fxmul_round(E_FX(3), E_FX(4)), E_FX(12));
    E_CHECK_EQ_INT(e_fxmul_round(1, E_FX_HALF), 1);           /* 0.5 LSB rounds up */
    E_CHECK_EQ_INT(e_fxmul(1, E_FX_HALF), 0);                 /* truncating version */
    E_CHECK_EQ_INT(e_fxmul_round(-3, E_FX_HALF), -1);         /* -1.5 LSB -> -1 */
    E_CHECK_EQ_INT(e_fxmul_round(E_FX(-2), E_FX(3)), E_FX(-6));

    /* saturation */
    E_CHECK_EQ_INT(e_fxadd_sat(E_FX_MAX, 1), E_FX_MAX);
    E_CHECK_EQ_INT(e_fxadd_sat(E_FX_MIN, -1), E_FX_MIN);
    E_CHECK_EQ_INT(e_fxadd_sat(E_FX(1), E_FX(2)), E_FX(3));
    E_CHECK_EQ_INT(e_fxsub_sat(E_FX_MIN, 1), E_FX_MIN);
    E_CHECK_EQ_INT(e_fxsub_sat(E_FX_MAX, -1), E_FX_MAX);
    E_CHECK_EQ_INT(e_fxsub_sat(0, E_FX_MIN), E_FX_MAX);
    E_CHECK_EQ_INT(e_fxmul_sat(E_FX(200), E_FX(200)), E_FX_MAX);
    E_CHECK_EQ_INT(e_fxmul_sat(E_FX(-200), E_FX(200)), E_FX_MIN);
    E_CHECK_EQ_INT(e_fxmul_sat(E_FX(2), E_FX(-3)), E_FX(-6));
    E_CHECK_EQ_INT(e_sat_i16(40000), INT16_MAX);
    E_CHECK_EQ_INT(e_sat_i16(-40000), INT16_MIN);
    E_CHECK_EQ_INT(e_sat_i16(-123), -123);

    /* abs / min / max / clamp */
    E_CHECK_EQ_INT(e_fxabs(E_FX(-5)), E_FX(5));
    E_CHECK_EQ_INT(e_fxabs(E_FX(5)), E_FX(5));
    E_CHECK_EQ_INT(e_fxabs(0), 0);
    E_CHECK_EQ_INT(e_fxabs(E_FX_MIN), E_FX_MAX);
    E_CHECK_EQ_INT(e_fxmin(-1, 1), -1);
    E_CHECK_EQ_INT(e_fxmax(-1, 1), 1);
    E_CHECK_EQ_INT(e_fxclamp(E_FX(5), 0, E_FX(2)), E_FX(2));
    E_CHECK_EQ_INT(e_fxclamp(E_FX(-5), 0, E_FX(2)), 0);
    E_CHECK_EQ_INT(e_fxclamp(E_FX(1), 0, E_FX(2)), E_FX(1));

    /* floor / ceil / round / frac */
    E_CHECK_EQ_INT(e_fxfloor(E_FX_FRAC(3, 2)), 1);
    E_CHECK_EQ_INT(e_fxfloor(-E_FX_FRAC(3, 2)), -2);
    E_CHECK_EQ_INT(e_fxfloor(E_FX(-2)), -2);
    E_CHECK_EQ_INT(e_fxceil(E_FX_FRAC(3, 2)), 2);
    E_CHECK_EQ_INT(e_fxceil(-E_FX_FRAC(3, 2)), -1);
    E_CHECK_EQ_INT(e_fxceil(E_FX(2)), 2);
    E_CHECK_EQ_INT(e_fxceil(1), 1);
    E_CHECK_EQ_INT(e_fxceil(E_FX_MAX), 32768);
    E_CHECK_EQ_INT(e_fxceil(E_FX_MIN), -32768);
    E_CHECK_EQ_INT(e_fxfloor(E_FX_MIN), -32768);
    E_CHECK_EQ_INT(e_fxfloor(E_FX_MAX), 32767);
    E_CHECK_EQ_INT(e_fxround(E_FX_FRAC(3, 2)), 2);
    E_CHECK_EQ_INT(e_fxround(-E_FX_FRAC(3, 2)), -1);         /* halves go towards +inf */
    E_CHECK_EQ_INT(e_fxround(E_FX_FRAC(7, 4)), 2);
    E_CHECK_EQ_INT(e_fxround(-E_FX_FRAC(7, 4)), -2);
    E_CHECK_EQ_INT(e_fxround(E_FX_MAX), 32768);
    E_CHECK_EQ_INT(e_fxfrac(-E_FX_FRAC(1, 4)), E_FX_FRAC(3, 4));
    E_CHECK_EQ_INT(e_fxfrac(E_FX_FRAC(5, 4)), E_FX_FRAC(1, 4));

    /* lerp */
    E_CHECK_EQ_INT(e_fxlerp(E_FX(10), E_FX(20), 0), E_FX(10));
    E_CHECK_EQ_INT(e_fxlerp(E_FX(10), E_FX(20), E_FX_ONE), E_FX(20));
    E_CHECK_EQ_INT(e_fxlerp(E_FX(10), E_FX(20), E_FX_HALF), E_FX(15));
    E_CHECK_EQ_INT(e_fxlerp(E_FX(-30000), E_FX(30000), E_FX_HALF), 0);   /* b - a overflows int32 */
    E_CHECK_EQ_INT(e_fxlerp(E_FX(-30000), E_FX(30000), E_FX_ONE), E_FX(30000));

    /* random checks of floor/ceil against doubles */
    for (i = 0; i < 100000; ++i) {
        e_fx x = (e_fx)rnd32();
        double d = (double)x / 65536.0;
        long long fl = (long long)d;
        if ((double)fl > d) --fl;
        E_CHECK_EQ_INT(e_fxfloor(x), fl);
        E_CHECK_EQ_INT(e_fxceil(x), (double)fl == d ? fl : fl + 1);
        if (too_many_failures()) return;
    }
}

/* ------------------------------------------------------------------------------------------ */
/* Square roots                                                                                 */
/* ------------------------------------------------------------------------------------------ */

E_TEST(sqrt)
{
    double maxerr = 0;
    uint32_t i;

    /* integer sqrt: edges */
    E_CHECK_EQ_INT(e_isqrt32(0), 0);
    E_CHECK_EQ_INT(e_isqrt32(1), 1);
    E_CHECK_EQ_INT(e_isqrt32(2), 1);
    E_CHECK_EQ_INT(e_isqrt32(3), 1);
    E_CHECK_EQ_INT(e_isqrt32(4), 2);
    E_CHECK_EQ_INT(e_isqrt32(0xFFFFFFFFu), 65535);
    E_CHECK_EQ_INT(e_isqrt32(0xFFFE0001u), 65535);            /* 65535^2 */
    E_CHECK_EQ_INT(e_isqrt32(0xFFFE0000u), 65534);
    E_CHECK_EQ_INT(e_isqrt64(0), 0);
    E_CHECK_EQ_INT(e_isqrt64(UINT64_MAX), 0xFFFFFFFFu);
    E_CHECK_EQ_INT(e_isqrt64((uint64_t)0xFFFFFFFFu * 0xFFFFFFFFu), 0xFFFFFFFFu);
    E_CHECK_EQ_INT(e_isqrt64((uint64_t)0xFFFFFFFFu * 0xFFFFFFFFu - 1u), 0xFFFFFFFEu);
    E_CHECK_EQ_INT(e_isqrt64((uint64_t)1 << 32), 65536);
    E_CHECK_EQ_INT(e_isqrt64(((uint64_t)1 << 32) - 1u), 65535);

    /* integer sqrt: random, checked exactly with integer maths (r^2 <= x < (r+1)^2) */
    for (i = 0; i < 200000; ++i) {
        uint32_t x = rnd32() >> (rnd32() % 32u);
        uint64_t r = e_isqrt32(x);
        uint64_t x64 = ((uint64_t)rnd32() << 32 | rnd32()) >> (rnd32() % 64u);
        uint64_t r64 = e_isqrt64(x64);
        E_CHECK(r * r <= x && (r + 1) * (r + 1) > x);
        E_CHECK(r64 * r64 <= x64 && (r64 + 1) * (r64 + 1) - 1 >= x64);
        if (too_many_failures()) return;
    }

    /* fixed-point sqrt */
    E_CHECK_EQ_INT(e_fxsqrt(0), 0);
    E_CHECK_EQ_INT(e_fxsqrt(-E_FX(4)), 0);
    E_CHECK_EQ_INT(e_fxsqrt(E_FX_MIN), 0);
    E_CHECK_EQ_INT(e_fxsqrt(E_FX(4)), E_FX(2));
    E_CHECK_EQ_INT(e_fxsqrt(E_FX_ONE), E_FX_ONE);
    E_CHECK_EQ_INT(e_fxsqrt(E_FX(10000)), E_FX(100));
    E_CHECK_EQ_INT(e_fxsqrt(E_FX_FRAC(1, 4)), E_FX_HALF);
    E_CHECK_EQ_INT(e_fxsqrt(1), 256);                         /* sqrt(2^-16) = 2^-8 */
    for (i = 0; i < 1100000; ++i) {
        e_fx x = i < 100000 ? (e_fx)i : (e_fx)(rnd32() >> (1 + rnd32() % 31u));
        double ref = ref_sqrt((double)x * 65536.0);
        double err = d_abs((double)e_fxsqrt(x) - ref);
        if (err > maxerr) maxerr = err;
    }
    {
        double ref = ref_sqrt((double)E_FX_MAX * 65536.0);
        double err = d_abs((double)e_fxsqrt(E_FX_MAX) - ref);
        if (err > maxerr) maxerr = err;
    }
    REPORT("e_fxsqrt max error", maxerr, "LSB");
    CHECK_LE(maxerr, 0.5, "e_fxsqrt error");
}

/* ------------------------------------------------------------------------------------------ */
/* Reciprocal                                                                                   */
/* ------------------------------------------------------------------------------------------ */

E_TEST(recip)
{
    double maxerr = 0;
    int i;

    E_CHECK_EQ_INT(e_recip(0), E_FX_MAX);
    E_CHECK_EQ_INT(e_recip(1), E_FX_MAX);
    E_CHECK_EQ_INT(e_recip(2), E_FX_MAX);
    E_CHECK_EQ_INT(e_recip(-1), -E_FX_MAX);
    E_CHECK_EQ_INT(e_recip(-2), -E_FX_MAX);
    E_CHECK_EQ_INT(e_recip(E_FX_ONE), E_FX_ONE);
    E_CHECK_EQ_INT(e_recip(-E_FX_ONE), -E_FX_ONE);
    E_CHECK_EQ_INT(e_recip(E_FX(2)), E_FX_HALF);
    E_CHECK_EQ_INT(e_recip(E_FX_HALF), E_FX(2));
    E_CHECK_EQ_INT(e_recip(E_FX(4096)), 16);
    E_CHECK_EQ_INT(e_recip(E_FX_MIN), -2);                    /* 1 / -32768 */
    E_CHECK_EQ_INT(e_recip(E_FX_MAX), 2);

    for (i = 0; i < 2000000; ++i) {
        e_fx x = i < 65536 ? (e_fx)(i + 3) : rnd_fx_log();
        double ref, err;
        e_fx r;
        if (x >= -2 && x <= 2) continue;
        r = e_recip(x);
        ref = 4294967296.0 / (double)x;                     /* 2^32 / x, raw */
        err = d_abs((double)r - ref);
        if (err > maxerr) maxerr = err;
    }
    REPORT("e_recip max error (2M inputs, full range)", maxerr, "LSB");
    CHECK_LE(maxerr, 0.51, "e_recip error");
}

/* ------------------------------------------------------------------------------------------ */
/* Angles                                                                                       */
/* ------------------------------------------------------------------------------------------ */

E_TEST(trig)
{
    double maxsin = 0, maxcos = 0;
    int maxatan = 0, maxroundtrip = 0;
    long a;
    int i;

    E_CHECK_EQ_INT(e_sin(0), 0);
    E_CHECK_EQ_INT(e_sin(E_ANGLE_QUARTER), E_FX_ONE);
    E_CHECK_EQ_INT(e_sin(E_ANGLE_HALF), 0);
    E_CHECK_EQ_INT(e_sin(E_ANGLE_3QUARTER), -E_FX_ONE);
    E_CHECK_EQ_INT(e_cos(0), E_FX_ONE);
    E_CHECK_EQ_INT(e_cos(E_ANGLE_QUARTER), 0);
    E_CHECK_EQ_INT(e_cos(E_ANGLE_HALF), -E_FX_ONE);
    E_CHECK_EQ_INT(e_cos(E_ANGLE_3QUARTER), 0);
    E_CHECK_EQ_INT(E_ANGLE_DEG(90), E_ANGLE_QUARTER);
    E_CHECK_EQ_INT(E_ANGLE_DEG(-90), E_ANGLE_3QUARTER);
    E_CHECK_EQ_INT(E_ANGLE_DEG(45), E_ANGLE_EIGHTH);

    /* exhaustive sin / cos */
    for (a = 0; a < 65536; ++a) {
        double rad = (double)a * (2 * PI / 65536.0);
        double es = d_abs((double)e_sin((e_angle)a) - ref_sin(rad) * 65536.0);
        double ec = d_abs((double)e_cos((e_angle)a) - ref_cos(rad) * 65536.0);
        if (es > maxsin) maxsin = es;
        if (ec > maxcos) maxcos = ec;
        /* symmetry: sin(-a) == -sin(a) */
        E_CHECK_EQ_INT(e_sin((e_angle)(65536 - a)), -e_sin((e_angle)a));
        if (too_many_failures()) return;
    }
    REPORT("e_sin max error (all 65536 angles)", maxsin, "LSB");
    REPORT("e_cos max error (all 65536 angles)", maxcos, "LSB");
    CHECK_LE(maxsin, 0.7, "e_sin error");
    CHECK_LE(maxcos, 0.7, "e_cos error");

    /* atan2 edges */
    E_CHECK_EQ_INT(e_atan2(0, 0), 0);
    E_CHECK_EQ_INT(e_atan2(0, E_FX(5)), 0);
    E_CHECK_EQ_INT(e_atan2(E_FX(5), 0), E_ANGLE_QUARTER);
    E_CHECK_EQ_INT(e_atan2(0, E_FX(-5)), E_ANGLE_HALF);
    E_CHECK_EQ_INT(e_atan2(E_FX(-5), 0), E_ANGLE_3QUARTER);
    E_CHECK_EQ_INT(e_atan2(E_FX(3), E_FX(3)), E_ANGLE_EIGHTH);
    E_CHECK_EQ_INT(e_atan2(E_FX(-3), E_FX(-3)), E_ANGLE_HALF + E_ANGLE_EIGHTH);
    E_CHECK_EQ_INT(e_atan2(1, 1), E_ANGLE_EIGHTH);
    E_CHECK_EQ_INT(e_atan2(E_FX_MIN, 0), E_ANGLE_3QUARTER);
    E_CHECK_EQ_INT(e_atan2(0, E_FX_MIN), E_ANGLE_HALF);
    E_CHECK_EQ_INT(e_atan2(E_FX_MIN, E_FX_MIN), E_ANGLE_HALF + E_ANGLE_EIGHTH);
    E_CHECK_EQ_INT(e_atan2(E_FX_MAX, E_FX_MAX), E_ANGLE_EIGHTH);

    /* atan2 against a reference on circles of several radii, every angle */
    for (i = 0; i < 4; ++i) {
        static const double radii[4] = { 0.05, 1.0, 1000.0, 32000.0 };
        for (a = 0; a < 65536; ++a) {
            double rad = (double)a * (2 * PI / 65536.0);
            e_fx x = d2fx(ref_cos(rad) * radii[i]);
            e_fx y = d2fx(ref_sin(rad) * radii[i]);
            double ref = ref_atan2((double)y, (double)x) * 65536.0 / (2 * PI);
            e_angle refa = (e_angle)(long)(ref < 0 ? ref + 65536.0 + 0.5 : ref + 0.5);
            int d = angle_diff(e_atan2(y, x), refa);
            if (d > maxatan) maxatan = d;
            if (radii[i] >= 1.0) {
                int rt = angle_diff(e_atan2(e_sin((e_angle)a), e_cos((e_angle)a)), (e_angle)a);
                if (rt > maxroundtrip) maxroundtrip = rt;
            }
        }
    }
    /* random pairs over the full range */
    for (i = 0; i < 1000000; ++i) {
        e_fx x = rnd_fx_log(), y = rnd_fx_log();
        double ref = ref_atan2((double)y, (double)x) * 65536.0 / (2 * PI);
        e_angle refa = (e_angle)(long)(ref < 0 ? ref + 65536.0 + 0.5 : ref + 0.5);
        int d = angle_diff(e_atan2(y, x), refa);
        if (d > maxatan) maxatan = d;
    }
    REPORT("e_atan2 max error vs rounded reference", maxatan, "angle units");
    REPORT("e_atan2(e_sin(a), e_cos(a)) - a, max", maxroundtrip, "angle units");
    CHECK_LE(maxatan, 1, "e_atan2 error");
    CHECK_LE(maxroundtrip, 1, "atan2/sin/cos round trip");
}

/* ------------------------------------------------------------------------------------------ */
/* Vectors                                                                                      */
/* ------------------------------------------------------------------------------------------ */

E_TEST(vec)
{
    double maxdot = 0, maxcross = 0, maxlen = 0, maxnorm = 0, maxunit = 0, maxnorm2 = 0;
    int i;
    e_vec3 a = e_v3(E_FX(1), E_FX(2), E_FX(3)), b = e_v3(E_FX(4), E_FX(-5), E_FX(6));
    e_vec3 r;
    e_vec2 r2;

    r = e_vec3_add(a, b);
    E_CHECK(r.x == E_FX(5) && r.y == E_FX(-3) && r.z == E_FX(9));
    r = e_vec3_sub(a, b);
    E_CHECK(r.x == E_FX(-3) && r.y == E_FX(7) && r.z == E_FX(-3));
    r = e_vec3_neg(a);
    E_CHECK(r.x == E_FX(-1) && r.y == E_FX(-2) && r.z == E_FX(-3));
    r = e_vec3_scale(a, E_FX_HALF);
    E_CHECK(r.x == E_FX_HALF && r.y == E_FX(1) && r.z == E_FX_FRAC(3, 2));
    E_CHECK_EQ_INT(e_vec3_dot(a, b), E_FX(12));
    r = e_vec3_cross(a, b);                                 /* (2*6 - 3*-5, 3*4 - 1*6, 1*-5 - 2*4) */
    E_CHECK(r.x == E_FX(27) && r.y == E_FX(6) && r.z == E_FX(-13));
    r = e_vec3_cross(e_v3(E_FX_ONE, 0, 0), e_v3(0, E_FX_ONE, 0));
    E_CHECK(r.x == 0 && r.y == 0 && r.z == E_FX_ONE);          /* right-handed: X x Y = Z */
    E_CHECK_EQ_INT(e_vec3_length(e_v3(E_FX(2), E_FX(3), E_FX(6))), E_FX(7));
    E_CHECK_EQ_INT(e_vec3_length(e_v3(0, 0, 0)), 0);
    E_CHECK_EQ_INT(e_vec3_length(e_v3(E_FX_MIN, E_FX_MIN, E_FX_MIN)), E_FX_MAX);   /* saturates */
    E_CHECK_EQ_INT(e_vec3_length(e_v3(E_FX_MIN, 0, 0)), E_FX_MAX);
    E_CHECK_EQ_INT(e_vec3_length(e_v3(-1, 0, 0)), 1);
    r = e_vec3_lerp(a, b, E_FX_HALF);
    E_CHECK(r.x == E_FX_FRAC(5, 2) && r.y == -E_FX_FRAC(3, 2) && r.z == E_FX_FRAC(9, 2));
    r = e_vec3_normalize(e_v3(0, 0, 0));
    E_CHECK(r.x == 0 && r.y == 0 && r.z == 0);
    r = e_vec3_normalize(e_v3(0, E_FX(-7), 0));
    E_CHECK(r.x == 0 && r.y == -E_FX_ONE && r.z == 0);
    r = e_vec3_normalize(e_v3(1, 0, 0));                    /* 1 LSB long */
    E_CHECK(r.x == E_FX_ONE && r.y == 0 && r.z == 0);
    r = e_vec3_normalize(e_v3(E_FX_MIN, 0, 0));
    E_CHECK(r.x == -E_FX_ONE && r.y == 0 && r.z == 0);
    r = e_vec3_normalize(e_v3(E_FX(2), E_FX(3), E_FX(6)));  /* (2, 3, 6) / 7 */
    E_CHECK(d_abs(fx2d(r.x) - 2.0 / 7) < 2e-5 && d_abs(fx2d(r.y) - 3.0 / 7) < 2e-5
          && d_abs(fx2d(r.z) - 6.0 / 7) < 2e-5);

    r2 = e_vec2_add(e_v2(E_FX(1), E_FX(2)), e_v2(E_FX(3), E_FX(4)));
    E_CHECK(r2.x == E_FX(4) && r2.y == E_FX(6));
    r2 = e_vec2_sub(e_v2(E_FX(1), E_FX(2)), e_v2(E_FX(3), E_FX(4)));
    E_CHECK(r2.x == E_FX(-2) && r2.y == E_FX(-2));
    r2 = e_vec2_neg(e_v2(E_FX(1), E_FX(-2)));
    E_CHECK(r2.x == E_FX(-1) && r2.y == E_FX(2));
    r2 = e_vec2_scale(e_v2(E_FX(1), E_FX(-2)), E_FX(3));
    E_CHECK(r2.x == E_FX(3) && r2.y == E_FX(-6));
    E_CHECK_EQ_INT(e_vec2_dot(e_v2(E_FX(1), E_FX(2)), e_v2(E_FX(3), E_FX(4))), E_FX(11));
    E_CHECK_EQ_INT(e_vec2_cross(e_v2(E_FX(1), 0), e_v2(0, E_FX(1))), E_FX_ONE);
    E_CHECK_EQ_INT(e_vec2_length(e_v2(E_FX(3), E_FX(-4))), E_FX(5));
    E_CHECK_EQ_INT(e_vec2_length(e_v2(E_FX_MIN, E_FX_MIN)), E_FX_MAX);
    r2 = e_vec2_lerp(e_v2(0, E_FX(10)), e_v2(E_FX(10), 0), E_FX_FRAC(1, 4));
    E_CHECK(r2.x == E_FX_FRAC(5, 2) && r2.y == E_FX_FRAC(15, 2));
    r2 = e_vec2_normalize(e_v2(E_FX(3), E_FX(-4)));
    E_CHECK(d_abs(fx2d(r2.x) - 0.6) < 2e-5 && d_abs(fx2d(r2.y) + 0.8) < 2e-5);
    r2 = e_vec2_normalize(e_v2(0, 0));
    E_CHECK(r2.x == 0 && r2.y == 0);

    /* big vectors: dot64 does not overflow */
    {
        e_vec3 big = e_v3(E_FX(26000), E_FX(-26000), E_FX(26000));
        int64_t d = e_vec3_dot64(big, big);
        E_CHECK(d == (int64_t)3 * E_FX(26000) * E_FX(26000));
        E_CHECK(e_vec2_dot64(e_v2(E_FX_MAX, E_FX_MIN), e_v2(E_FX_MAX, E_FX_MIN))
              == (int64_t)E_FX_MAX * E_FX_MAX + (int64_t)E_FX_MIN * E_FX_MIN);
    }

    for (i = 0; i < 300000; ++i) {
        /* dot / cross on values that cannot overflow (|v| <= 100) */
        e_vec3 u = e_v3(rnd_fx_range(100), rnd_fx_range(100), rnd_fx_range(100));
        e_vec3 v = e_v3(rnd_fx_range(100), rnd_fx_range(100), rnd_fx_range(100));
        double ux = fx2d(u.x), uy = fx2d(u.y), uz = fx2d(u.z);
        double vx = fx2d(v.x), vy = fx2d(v.y), vz = fx2d(v.z);
        double ref, err, l, nx, ny, nz;
        e_vec3 c = e_vec3_cross(u, v), n;
        e_vec3 w;
        e_vec2 n2;
        err = d_abs(fx2d(e_vec3_dot(u, v)) - (ux * vx + uy * vy + uz * vz)) * 65536.0;
        if (err > maxdot) maxdot = err;
        err = d_abs(fx2d(c.x) - (uy * vz - uz * vy)) * 65536.0;
        if (err > maxcross) maxcross = err;
        err = d_abs(fx2d(c.y) - (uz * vx - ux * vz)) * 65536.0;
        if (err > maxcross) maxcross = err;
        err = d_abs(fx2d(c.z) - (ux * vy - uy * vx)) * 65536.0;
        if (err > maxcross) maxcross = err;

        /* length and normalize over the full range, log-distributed magnitudes */
        w = e_v3(rnd_fx_log(), rnd_fx_log(), rnd_fx_log());
        if (i & 1) w.y >>= rnd32() % 31u;                   /* very unequal components */
        if (i & 2) w.z = 0;
        nx = (double)w.x; ny = (double)w.y; nz = (double)w.z;
        l = ref_sqrt(nx * nx + ny * ny + nz * nz);
        ref = l > 2147483647.0 ? 2147483647.0 : l;
        err = d_abs((double)e_vec3_length(w) - ref);
        if (err > maxlen) maxlen = err;
        n = e_vec3_normalize(w);
        err = d_abs((double)n.x - nx / l * 65536.0);
        if (err > maxnorm) maxnorm = err;
        err = d_abs((double)n.y - ny / l * 65536.0);
        if (err > maxnorm) maxnorm = err;
        err = d_abs((double)n.z - nz / l * 65536.0);
        if (err > maxnorm) maxnorm = err;
        {
            double nl = ref_sqrt((double)n.x * n.x + (double)n.y * n.y + (double)n.z * n.z);
            err = d_abs(nl - 65536.0);
            if (err > maxunit) maxunit = err;
        }
        n2 = e_vec2_normalize(e_v2(w.x, w.y));
        l = ref_sqrt(nx * nx + ny * ny);
        err = d_abs((double)n2.x - nx / l * 65536.0);
        if (err > maxnorm2) maxnorm2 = err;
        err = d_abs((double)n2.y - ny / l * 65536.0);
        if (err > maxnorm2) maxnorm2 = err;
    }
    REPORT("e_vec3_dot max error", maxdot, "LSB");
    REPORT("e_vec3_cross max error", maxcross, "LSB");
    REPORT("e_vec3_length max error (full range)", maxlen, "LSB");
    REPORT("e_vec3_normalize max component error", maxnorm, "LSB");
    REPORT("e_vec3_normalize max |length - 1|", maxunit, "LSB");
    REPORT("e_vec2_normalize max component error", maxnorm2, "LSB");
    CHECK_LE(maxdot, 0.5 + 1e-6, "e_vec3_dot error");
    CHECK_LE(maxcross, 0.5 + 1e-6, "e_vec3_cross error");
    CHECK_LE(maxlen, 0.5 + 1e-6, "e_vec3_length error");
    CHECK_LE(maxnorm, 1.5, "e_vec3_normalize error");
    CHECK_LE(maxunit, 2.0, "e_vec3_normalize unit length");
    CHECK_LE(maxnorm2, 1.5, "e_vec2_normalize error");
}

/* ------------------------------------------------------------------------------------------ */
/* Matrices and transforms                                                                      */
/* ------------------------------------------------------------------------------------------ */

/* Max |m - ref| in LSB, ref in doubles. */
static double mat_err(const e_mat3 *m, const double ref[3][3])
{
    double e = 0;
    int i, j;
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j) {
            double d = d_abs((double)m->m[i][j] - ref[i][j] * 65536.0);
            if (d > e) e = d;
        }
    return e;
}

static void ref_mul(double r[3][3], const double a[3][3], const double b[3][3])
{
    int i, j;
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j)
            r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}

static void ref_rot(double r[3][3], int axis, e_angle a)
{
    double rad = (double)a * (2 * PI / 65536.0), s = ref_sin(rad), c = ref_cos(rad);
    int i, j;
    for (i = 0; i < 3; ++i)
        for (j = 0; j < 3; ++j)
            r[i][j] = i == j ? 1.0 : 0.0;
    if (axis == 0) { r[1][1] = c; r[1][2] = -s; r[2][1] = s; r[2][2] = c; }
    if (axis == 1) { r[0][0] = c; r[0][2] = s; r[2][0] = -s; r[2][2] = c; }
    if (axis == 2) { r[0][0] = c; r[0][1] = -s; r[1][0] = s; r[1][1] = c; }
}

E_TEST(mat)
{
    double maxrot = 0, maxyp = 0, maxypr = 0, maxmv = 0, maxortho = 0, maxinv = 0;
    int i, j, k;
    e_mat3 id = e_mat3_identity();
    e_vec3 v = e_v3(E_FX(1), E_FX(2), E_FX(3)), r;

    r = e_mat3_mul_vec(&id, v);
    E_CHECK(r.x == v.x && r.y == v.y && r.z == v.z);
    {
        /* 90 deg about Y maps +Z to +X and +X to -Z (right-handed) */
        e_mat3 ry = e_mat3_rot_y(E_ANGLE_QUARTER);
        e_mat3 rz = e_mat3_rot_z(E_ANGLE_QUARTER);
        e_mat3 rx = e_mat3_rot_x(E_ANGLE_QUARTER);
        r = e_mat3_mul_vec(&ry, e_v3(0, 0, E_FX_ONE));
        E_CHECK(r.x == E_FX_ONE && r.y == 0 && r.z == 0);
        r = e_mat3_mul_vec(&ry, e_v3(E_FX_ONE, 0, 0));
        E_CHECK(r.x == 0 && r.y == 0 && r.z == -E_FX_ONE);
        r = e_mat3_mul_vec(&rz, e_v3(E_FX_ONE, 0, 0));      /* X -> Y */
        E_CHECK(r.x == 0 && r.y == E_FX_ONE && r.z == 0);
        r = e_mat3_mul_vec(&rx, e_v3(0, E_FX_ONE, 0));      /* Y -> Z */
        E_CHECK(r.x == 0 && r.y == 0 && r.z == E_FX_ONE);
    }
    {
        e_mat3 a, t, tt;
        for (i = 0; i < 3; ++i)
            for (j = 0; j < 3; ++j)
                a.m[i][j] = E_FX(i * 3 + j);
        t = e_mat3_transpose(&a);
        tt = e_mat3_transpose(&t);
        for (i = 0; i < 3; ++i)
            for (j = 0; j < 3; ++j) {
                E_CHECK_EQ_INT(t.m[i][j], a.m[j][i]);
                E_CHECK_EQ_INT(tt.m[i][j], a.m[i][j]);
            }
        t = e_mat3_mul(&a, &id);
        for (i = 0; i < 3; ++i)
            for (j = 0; j < 3; ++j)
                E_CHECK_EQ_INT(t.m[i][j], a.m[i][j]);
        r = e_mat3_mul_vec(&a, v);                         /* rows (0,1,2) (3,4,5) (6,7,8) */
        E_CHECK(r.x == E_FX(8) && r.y == E_FX(26) && r.z == E_FX(44));
        r = e_mat3_mul_vec_t(&a, v);                       /* columns */
        E_CHECK(r.x == E_FX(24) && r.y == E_FX(30) && r.z == E_FX(36));
    }

    for (k = 0; k < 20000; ++k) {
        e_angle yaw = (e_angle)rnd32(), pitch = (e_angle)rnd32(), roll = (e_angle)rnd32();
        double rx[3][3], ry[3][3], rz[3][3], ryx[3][3], ryxz[3][3];
        e_mat3 mx = e_mat3_rot_x(pitch), my = e_mat3_rot_y(yaw), mz = e_mat3_rot_z(roll);
        e_mat3 yp = e_mat3_yaw_pitch(yaw, pitch), ypr = e_mat3_yaw_pitch_roll(yaw, pitch, roll);
        e_mat3 yp2 = e_mat3_mul(&my, &mx);
        e_mat3 mtm, ypt;
        e_vec3 p = e_v3(rnd_fx_range(1000), rnd_fx_range(1000), rnd_fx_range(1000));
        e_vec3 q;
        double e;
        ref_rot(rx, 0, pitch);
        ref_rot(ry, 1, yaw);
        ref_rot(rz, 2, roll);
        ref_mul(ryx, ry, rx);
        ref_mul(ryxz, ryx, rz);
        e = mat_err(&mx, rx); if (e > maxrot) maxrot = e;
        e = mat_err(&my, ry); if (e > maxrot) maxrot = e;
        e = mat_err(&mz, rz); if (e > maxrot) maxrot = e;
        e = mat_err(&yp, ryx); if (e > maxyp) maxyp = e;
        e = mat_err(&yp2, ryx); if (e > maxyp) maxyp = e;
        e = mat_err(&ypr, ryxz); if (e > maxypr) maxypr = e;

        /* mat x vec against doubles, using the fixed-point matrix as the reference input */
        q = e_mat3_mul_vec(&ypr, p);
        for (i = 0; i < 3; ++i) {
            double ref = 0, got = i == 0 ? (double)q.x : i == 1 ? (double)q.y : (double)q.z;
            ref += (double)ypr.m[i][0] * p.x / 65536.0;
            ref += (double)ypr.m[i][1] * p.y / 65536.0;
            ref += (double)ypr.m[i][2] * p.z / 65536.0;
            e = d_abs(got - ref);
            if (e > maxmv) maxmv = e;
        }

        /* orthonormality: R^T R ~ I */
        ypt = e_mat3_transpose(&ypr);
        mtm = e_mat3_mul(&ypt, &ypr);
        for (i = 0; i < 3; ++i)
            for (j = 0; j < 3; ++j) {
                e = d_abs((double)mtm.m[i][j] - (i == j ? 65536.0 : 0.0));
                if (e > maxortho) maxortho = e;
            }

        /* rigid transform round trip: x^-1 (x p) ~ p and (x^-1 * x) p ~ p, with a translation
         * up to 10 km and |p| up to 100 m per axis (camera-relative scale). The error comes
         * from R^T R != I (a few LSB per entry) times |p|, not from the translation. */
        {
            e_vec3 t = e_v3(rnd_fx_range(10000), rnd_fx_range(10000), rnd_fx_range(500));
            e_vec3 pr = e_v3(rnd_fx_range(100), rnd_fx_range(100), rnd_fx_range(100));
            e_xform x = e_xform_make(&ypr, t);
            e_xform xi = e_xform_inverse_rigid(&x);
            e_xform both = e_xform_mul(&xi, &x);
            e_vec3 w = e_xform_apply(&x, pr);
            e_vec3 back = e_xform_apply(&xi, w);
            e_vec3 back2 = e_xform_apply(&both, pr);
            e_vec3 dir = e_xform_apply_dir(&x, pr);
            e_vec3 lin = e_mat3_mul_vec(&ypr, pr);
            double bound = 4.0 * (d_abs(pr.x) + d_abs(pr.y) + d_abs(pr.z)) / 65536.0 + 2.0;
            E_CHECK(dir.x == lin.x && dir.y == lin.y && dir.z == lin.z);
            E_CHECK(w.x == lin.x + t.x && w.y == lin.y + t.y && w.z == lin.z + t.z);
            E_CHECK(both.t.x == 0 && both.t.y == 0 && both.t.z == 0);
            e = d_abs((double)back.x - pr.x);
            if (e > maxinv) maxinv = e;
            CHECK_LE(e, bound, "rigid inverse round trip x (LSB)");
            e = d_abs((double)back.y - pr.y);
            if (e > maxinv) maxinv = e;
            CHECK_LE(e, bound, "rigid inverse round trip y (LSB)");
            e = d_abs((double)back.z - pr.z);
            if (e > maxinv) maxinv = e;
            CHECK_LE(e, bound, "rigid inverse round trip z (LSB)");
            e = d_abs((double)back2.x - pr.x);
            CHECK_LE(e, bound, "xform_mul(inverse, x) round trip x (LSB)");
            e = d_abs((double)back2.y - pr.y);
            CHECK_LE(e, bound, "xform_mul(inverse, x) round trip y (LSB)");
            e = d_abs((double)back2.z - pr.z);
            CHECK_LE(e, bound, "xform_mul(inverse, x) round trip z (LSB)");
        }
        if (too_many_failures()) return;
    }
    {
        e_xform xid = e_xform_identity();
        r = e_xform_apply(&xid, v);
        E_CHECK(r.x == v.x && r.y == v.y && r.z == v.z);
    }
    REPORT("e_mat3_rot_x/y/z max entry error", maxrot, "LSB");
    REPORT("e_mat3_yaw_pitch max entry error", maxyp, "LSB");
    REPORT("e_mat3_yaw_pitch_roll max entry error", maxypr, "LSB");
    REPORT("e_mat3_mul_vec rounding error", maxmv, "LSB");
    REPORT("R^T R - I max entry error", maxortho, "LSB");
    REPORT("rigid inverse round trip, |p| <= 100 m/axis", maxinv / 65536.0 * 1000.0, "mm");
    CHECK_LE(maxrot, 1.0, "rotation entry error");
    CHECK_LE(maxyp, 2.0, "yaw/pitch entry error");
    CHECK_LE(maxypr, 3.0, "yaw/pitch/roll entry error");
    CHECK_LE(maxmv, 0.5 + 1e-6, "mat x vec rounding");
    CHECK_LE(maxortho, 8.0, "orthonormality");
}
