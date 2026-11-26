/*
 * e_math.h - fixed-point maths for tinyengine (header-only).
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
 * Flash cost of the LUTs: ~2 KB (sine 1032 B, reciprocal 514 B, atan 516 B), static const,
 * so a translation unit that does not use them does not keep them. If several engine .c files
 * end up using them, moving the tables to an e_math.c is a mechanical change.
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
/* Look-up tables (generated offline, see the comments for the formulas)                        */
/* ------------------------------------------------------------------------------------------ */

/* e__sin_lut[i] = round(sin(i * h) * (1 + h^2 / 16) * 2^30), h = pi / 512, i = 0..256 (a quarter
 * turn in 256 steps), plus one guard entry so the interpolation can always read [i + 1].
 * Q30 keeps the interpolation free of table rounding; the (1 + h^2/16) factor lifts the nodes
 * by half the chord error, which centres the linear-interpolation error on zero. */
static const int32_t e__sin_lut[258] = {
             0,    6588371,   13176495,   19764122,   26351005,   32936897,
      39521548,   46104711,   52686138,   59265582,   65842794,   72417528,
      78989535,   85558568,   92124379,   98686723,  105245351,  111800016,
     118350472,  124896473,  131437771,  137974121,  144505275,  151030990,
     157551018,  164065114,  170573034,  177074531,  183569362,  190057282,
     196538046,  203011410,  209477131,  215934966,  222384670,  228826002,
     235258719,  241682578,  248097338,  254502758,  260898595,  267284610,
     273660562,  280026211,  286381317,  292725640,  299058943,  305380986,
     311691532,  317990343,  324277182,  330551812,  336813997,  343063501,
     349300088,  355523525,  361733577,  367930009,  374112590,  380281085,
     386435262,  392574891,  398699739,  404809577,  410904174,  416983300,
     423046727,  429094227,  435125572,  441140534,  447138888,  453120407,
     459084866,  465032041,  470961708,  476873644,  482767625,  488643431,
     494500839,  500339630,  506159583,  511960480,  517742101,  523504230,
     529246649,  534969143,  540671495,  546353491,  552014917,  557655560,
     563275208,  568873649,  574450672,  580006067,  585539626,  591051139,
     596540399,  602007200,  607451336,  612872601,  618270793,  623645706,
     628997140,  634324892,  639628763,  644908552,  650164060,  655395090,
     660601445,  665782928,  670939345,  676070502,  681176205,  686256262,
     691310482,  696338674,  701340650,  706316221,  711265199,  716187398,
     721082634,  725950721,  730791476,  735604718,  740390264,  745147936,
     749877552,  754578937,  759251912,  763896301,  768511930,  773098625,
     777656214,  782184524,  786683385,  791152628,  795592085,  800001588,
     804380971,  808730070,  813048721,  817336761,  821594029,  825820364,
     830015607,  834179601,  838312188,  842413214,  846482523,  850519962,
     854525380,  858498626,  862439549,  866348002,  870223838,  874066910,
     877877074,  881654187,  885398105,  889108689,  892785799,  896429296,
     900039042,  903614903,  907156743,  910664429,  914137829,  917576812,
     920981249,  924351012,  927685973,  930986008,  934250991,  937480801,
     940675314,  943834412,  946957975,  950045886,  953098028,  956114286,
     959094547,  962038699,  964946631,  967818232,  970653397,  973452016,
     976213986,  978939201,  981627560,  984278962,  986893306,  989470494,
     992010429,  994513015,  996978158,  999405766, 1001795747, 1004148011,
    1006462469, 1008739034, 1010977621, 1013178145, 1015340524, 1017464675,
    1019550520, 1021597979, 1023606975, 1025577434, 1027509279, 1029402440,
    1031256844, 1033072422, 1034849106, 1036586828, 1038285523, 1039945127,
    1041565578, 1043146815, 1044688777, 1046191408, 1047654650, 1049078449,
    1050462750, 1051807502, 1053112654, 1054378157, 1055603963, 1056790027,
    1057936302, 1059042747, 1060109320, 1061135980, 1062122689, 1063069410,
    1063976107, 1064842745, 1065669293, 1066455719, 1067201994, 1067908089,
    1068573978, 1069199636, 1069785039, 1070330165, 1070834994, 1071299506,
    1071723685, 1072107514, 1072450979, 1072754066, 1073016765, 1073239065,
    1073420959, 1073562439, 1073663500, 1073724138, 1073744351, 1073724138,
};

/* e__recip_lut[i] = round(65536 / (1 + i / 256)) - 32768, i = 0..256 (1/M for M in [1, 2]).
 * Stored minus 32768 so that the Q16 values [32768, 65536] fit a uint16_t. */
static const uint16_t e__recip_lut[257] = {
    32768, 32513, 32260, 32009, 31760, 31513, 31267, 31024, 30782, 30542,
    30304, 30068, 29834, 29601, 29370, 29141, 28913, 28687, 28463, 28240,
    28019, 27800, 27582, 27365, 27151, 26937, 26726, 26515, 26307, 26099,
    25894, 25689, 25486, 25285, 25084, 24886, 24688, 24492, 24297, 24104,
    23912, 23721, 23531, 23343, 23156, 22970, 22786, 22602, 22420, 22239,
    22060, 21881, 21703, 21527, 21352, 21178, 21005, 20833, 20663, 20493,
    20324, 20157, 19991, 19825, 19661, 19497, 19335, 19174, 19014, 18854,
    18696, 18538, 18382, 18227, 18072, 17918, 17766, 17614, 17463, 17313,
    17164, 17016, 16869, 16722, 16577, 16432, 16288, 16145, 16003, 15862,
    15721, 15581, 15442, 15304, 15167, 15030, 14895, 14760, 14625, 14492,
    14359, 14227, 14096, 13965, 13835, 13706, 13578, 13450, 13323, 13197,
    13071, 12946, 12822, 12699, 12576, 12454, 12332, 12211, 12091, 11971,
    11852, 11734, 11616, 11499, 11383, 11267, 11151, 11037, 10923, 10809,
    10696, 10584, 10472, 10361, 10251, 10140, 10031,  9922,  9814,  9706,
     9599,  9492,  9386,  9280,  9175,  9070,  8966,  8863,  8760,  8657,
     8555,  8454,  8353,  8252,  8152,  8052,  7953,  7855,  7757,  7659,
     7562,  7465,  7369,  7273,  7178,  7083,  6988,  6894,  6801,  6708,
     6615,  6523,  6431,  6340,  6249,  6158,  6068,  5978,  5889,  5800,
     5712,  5624,  5536,  5449,  5362,  5276,  5190,  5104,  5019,  4934,
     4849,  4765,  4681,  4598,  4515,  4432,  4350,  4268,  4186,  4105,
     4024,  3944,  3863,  3784,  3704,  3625,  3546,  3468,  3390,  3312,
     3235,  3158,  3081,  3004,  2928,  2852,  2777,  2702,  2627,  2552,
     2478,  2404,  2331,  2258,  2185,  2112,  2040,  1967,  1896,  1824,
     1753,  1682,  1612,  1541,  1471,  1401,  1332,  1263,  1194,  1125,
     1057,   989,   921,   854,   786,   719,   653,   586,   520,   454,
      389,   323,   258,   193,   129,    64,     0,
};

/* e__atan_lut[i] = round(atan(i / 256) * 65536 / (2 pi)), i = 0..256, in e_angle units,
 * plus one guard entry. */
static const uint16_t e__atan_lut[258] = {
       0,   41,   81,  122,  163,  204,  244,  285,  326,  367,
     407,  448,  489,  529,  570,  610,  651,  692,  732,  773,
     813,  854,  894,  935,  975, 1015, 1056, 1096, 1136, 1177,
    1217, 1257, 1297, 1337, 1377, 1417, 1457, 1497, 1537, 1577,
    1617, 1656, 1696, 1736, 1775, 1815, 1854, 1894, 1933, 1973,
    2012, 2051, 2090, 2129, 2168, 2207, 2246, 2285, 2324, 2363,
    2401, 2440, 2478, 2517, 2555, 2594, 2632, 2670, 2708, 2746,
    2784, 2822, 2860, 2897, 2935, 2973, 3010, 3047, 3085, 3122,
    3159, 3196, 3233, 3270, 3307, 3344, 3380, 3417, 3453, 3490,
    3526, 3562, 3599, 3635, 3670, 3706, 3742, 3778, 3813, 3849,
    3884, 3920, 3955, 3990, 4025, 4060, 4095, 4129, 4164, 4199,
    4233, 4267, 4302, 4336, 4370, 4404, 4438, 4471, 4505, 4539,
    4572, 4605, 4639, 4672, 4705, 4738, 4771, 4803, 4836, 4869,
    4901, 4933, 4966, 4998, 5030, 5062, 5094, 5125, 5157, 5188,
    5220, 5251, 5282, 5313, 5344, 5375, 5406, 5437, 5467, 5498,
    5528, 5559, 5589, 5619, 5649, 5679, 5708, 5738, 5768, 5797,
    5826, 5856, 5885, 5914, 5943, 5972, 6000, 6029, 6058, 6086,
    6114, 6142, 6171, 6199, 6227, 6254, 6282, 6310, 6337, 6365,
    6392, 6419, 6446, 6473, 6500, 6527, 6554, 6580, 6607, 6633,
    6660, 6686, 6712, 6738, 6764, 6790, 6815, 6841, 6867, 6892,
    6917, 6943, 6968, 6993, 7018, 7043, 7068, 7092, 7117, 7141,
    7166, 7190, 7214, 7238, 7262, 7286, 7310, 7334, 7358, 7381,
    7405, 7428, 7451, 7475, 7498, 7521, 7544, 7566, 7589, 7612,
    7635, 7657, 7679, 7702, 7724, 7746, 7768, 7790, 7812, 7834,
    7856, 7877, 7899, 7920, 7942, 7963, 7984, 8005, 8026, 8047,
    8068, 8089, 8110, 8131, 8151, 8172, 8192, 8212,
};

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
