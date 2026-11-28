/*
 * test_types.c - tests of e_types.h: fixed point, colours, angles, asserts.
 */
#include "e_test.h"
#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"

#include <math.h>

/* Exact reference for e_fxmul: floor(a * b / 65536). Exact in double as long
 * as |a * b| < 2^53. */
static double ref_fxmul(e_fx a, e_fx b)
{
    return floor((double)a * (double)b / 65536.0);
}

/* Exact reference for e_fxdiv: trunc(a * 65536 / b). */
static double ref_fxdiv(e_fx a, e_fx b)
{
    double q = (double)a * 65536.0 / (double)b;
    return q < 0.0 ? ceil(q) : floor(q);
}

/* Small deterministic pseudo-random generator (xorshift32). */
static uint32_t rng_state = 0x12345678u;
static uint32_t rng(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

E_TEST(fx_constants)
{
    E_CHECK_EQ_INT(E_FX_ONE, 65536);
    E_CHECK_EQ_INT(E_FX_HALF, 32768);
    E_CHECK_EQ_INT(E_FX(0), 0);
    E_CHECK_EQ_INT(E_FX(3), 3 * 65536);
    E_CHECK_EQ_INT(E_FX(-3), -3 * 65536);
    E_CHECK_EQ_INT(E_FX(32767), 32767 * 65536);
}

E_TEST(fx_frac)
{
    E_CHECK_EQ_INT(E_FX_FRAC(1, 4), 16384);
    E_CHECK_EQ_INT(E_FX_FRAC(1, 2), 32768);
    E_CHECK_EQ_INT(E_FX_FRAC(-3, 2), -98304);
    E_CHECK_EQ_INT(E_FX_FRAC(1, 3), 21845);          /* truncated */
    E_CHECK_EQ_INT(E_FX_FRAC(-1, 3), -21845);        /* toward zero */
    E_CHECK_EQ_INT(E_FX_FRAC(981, 100), 642908);     /* 9.81 */
    E_CHECK_EQ_INT(E_FX_FRAC(10, 1), E_FX(10));
    E_CHECK_NEAR(E_FX_FRAC(12, 13) / 65536.0, 12.0 / 13.0, 1.0 / 65536.0);
}

E_TEST(fx_frac_is_a_constant_expression)
{
    static const e_fx table[2] = { E_FX_FRAC(1, 8), E_FX_FRAC(7, 8) };
    E_CHECK_EQ_INT(table[0], 8192);
    E_CHECK_EQ_INT(table[1], 57344);
}

E_TEST(fx_to_int)
{
    E_CHECK_EQ_INT(E_FX_INT(E_FX(5)), 5);
    E_CHECK_EQ_INT(E_FX_INT(E_FX_FRAC(5, 2)), 2);
    E_CHECK_EQ_INT(E_FX_INT(E_FX_FRAC(-5, 2)), -3);  /* floor */
    E_CHECK_EQ_INT(E_FX_ROUND(E_FX_FRAC(5, 2)), 3);
    E_CHECK_EQ_INT(E_FX_ROUND(E_FX_FRAC(9, 4)), 2);
    E_CHECK_EQ_INT(E_FX_ROUND(E_FX_FRAC(-9, 4)), -2);
    E_CHECK_EQ_INT(E_FX_FRACT(E_FX_FRAC(9, 4)), 16384);
}

E_TEST(fxmul_exact_values)
{
    E_CHECK_EQ_INT(e_fxmul(E_FX(2), E_FX(3)), E_FX(6));
    E_CHECK_EQ_INT(e_fxmul(E_FX(-2), E_FX(3)), E_FX(-6));
    E_CHECK_EQ_INT(e_fxmul(E_FX(-2), E_FX(-3)), E_FX(6));
    E_CHECK_EQ_INT(e_fxmul(E_FX_HALF, E_FX_HALF), E_FX_FRAC(1, 4));
    E_CHECK_EQ_INT(e_fxmul(E_FX(100), E_FX(200)), E_FX(20000));  /* needs 64 bits */
    E_CHECK_EQ_INT(e_fxmul(E_FX(181), E_FX(181)), E_FX(32761));
    E_CHECK_EQ_INT(e_fxmul(1, 1), 0);                            /* underflow */
    E_CHECK_EQ_INT(e_fxmul(-1, 1), -1);                          /* floor */
    E_CHECK_EQ_INT(e_fxmul(E_FX(7), 0), 0);
    E_CHECK_EQ_INT(e_fxmul(E_FX_ONE, 123456), 123456);
}

E_TEST(fxmul_matches_reference)
{
    int i;
    for (i = 0; i < 100000; ++i) {
        /* |a|, |b| < 2^23 (128.0): the product fits in e_fx and in a double. */
        e_fx a = (e_fx)(rng() & 0xFFFFFFu) - 0x800000;
        e_fx b = (e_fx)(rng() & 0xFFFFFFu) - 0x800000;
        double ref = ref_fxmul(a, b);
        if ((double)e_fxmul(a, b) != ref) {
            E_CHECK_EQ_INT(e_fxmul(a, b), (long long)ref);
            break;
        }
    }
    E_CHECK(i == 100000);
}

E_TEST(fxdiv_exact_values)
{
    E_CHECK_EQ_INT(e_fxdiv(E_FX(6), E_FX(3)), E_FX(2));
    E_CHECK_EQ_INT(e_fxdiv(E_FX(1), E_FX(4)), E_FX_FRAC(1, 4));
    E_CHECK_EQ_INT(e_fxdiv(E_FX(1), E_FX(3)), 21845);
    E_CHECK_EQ_INT(e_fxdiv(E_FX(-7), E_FX(2)), E_FX_FRAC(-7, 2));
    E_CHECK_EQ_INT(e_fxdiv(E_FX(-1), E_FX(3)), -21845);           /* toward zero */
    E_CHECK_EQ_INT(e_fxdiv(E_FX(20000), E_FX(2)), E_FX(10000));   /* needs 64 bits */
    E_CHECK_EQ_INT(e_fxdiv(E_FX(1), E_FX_FRAC(1, 1000)), 66076419); /* 1 / (65 / 65536) */
}

E_TEST(fxdiv_matches_reference)
{
    int i;
    for (i = 0; i < 100000; ++i) {
        e_fx a = (e_fx)(rng() & 0xFFFFFFu) - 0x800000;      /* +-128 */
        e_fx b = (e_fx)(rng() & 0xFFFFFFu) - 0x800000;
        double ref;
        if (b > -E_FX(1) && b < E_FX(1)) {
            continue;  /* keep the quotient within +-128 */
        }
        ref = ref_fxdiv(a, b);
        if ((double)e_fxdiv(a, b) != ref) {
            E_CHECK_EQ_INT(e_fxdiv(a, b), (long long)ref);
            break;
        }
    }
    E_CHECK(i == 100000);
}

E_TEST(fxdiv_by_zero_asserts)
{
    E_EXPECT_ASSERT(e_fxdiv(E_FX(1), 0));
}

E_TEST(rgb565)
{
    E_CHECK_EQ_INT(E_RGB(0, 0, 0), 0x0000);
    E_CHECK_EQ_INT(E_RGB(255, 255, 255), 0xFFFF);
    E_CHECK_EQ_INT(E_RGB(255, 0, 0), 0xF800);
    E_CHECK_EQ_INT(E_RGB(0, 255, 0), 0x07E0);
    E_CHECK_EQ_INT(E_RGB(0, 0, 255), 0x001F);
    E_CHECK_EQ_INT(E_RGB(8, 4, 8), 0x0821);
    E_CHECK_EQ_INT(E_RGB(7, 3, 7), 0x0000);   /* below one step: dropped */
    E_CHECK_EQ_INT(sizeof(e_color), 2);
}

E_TEST(rgb565_round_trip)
{
    E_CHECK_EQ_INT(E_COLOR_R8(0xF800), 255);
    E_CHECK_EQ_INT(E_COLOR_G8(0x07E0), 255);
    E_CHECK_EQ_INT(E_COLOR_B8(0x001F), 255);
    E_CHECK_EQ_INT(E_COLOR_R8(0x07FF), 0);
    E_CHECK_EQ_INT(E_COLOR_R8(E_RGB(200, 100, 50)), 206);   /* 200 -> 25 -> 206 */
    E_CHECK_EQ_INT(E_COLOR_G8(E_RGB(200, 100, 50)), 101);   /* 100 -> 25 -> 101 */
    E_CHECK_EQ_INT(E_COLOR_B8(E_RGB(200, 100, 50)), 49);    /*  50 ->  6 ->  49 */
}

E_TEST(angles)
{
    E_CHECK_EQ_INT(E_ANGLE_DEG(0), 0);
    E_CHECK_EQ_INT(E_ANGLE_DEG(90), E_ANGLE_QUARTER);
    E_CHECK_EQ_INT(E_ANGLE_DEG(180), E_ANGLE_HALF);
    E_CHECK_EQ_INT(E_ANGLE_DEG(270), E_ANGLE_3QUARTER);
    E_CHECK_EQ_INT(E_ANGLE_DEG(360), 0);
    E_CHECK_EQ_INT(E_ANGLE_DEG(-90), E_ANGLE_3QUARTER);
    E_CHECK_EQ_INT((e_angle)(E_ANGLE_3QUARTER + E_ANGLE_HALF), E_ANGLE_QUARTER);
}

E_TEST(config_and_asset_constants)
{
    E_CHECK_EQ_INT(E_SCREEN_H % E_BAND_H, 0);
    E_CHECK_EQ_INT(E_BAND_COUNT * E_BAND_H, E_SCREEN_H);
    E_CHECK_EQ_INT(E_CELL_SIZE, E_FX(2));
    E_CHECK_EQ_INT(E_CHUNK_SIZE, E_FX(32));
    E_CHECK_EQ_INT(E_HEIGHT_STEP, 16384);
    E_CHECK_EQ_INT(E_VTX_TO_FX(E_VTX_ONE), E_FX_ONE);
    E_CHECK_EQ_INT(E_VTX_TO_FX(-384), E_FX_FRAC(-3, 2));
    E_CHECK_EQ_INT(sizeof(e_face), 12);
    E_CHECK_EQ_INT(sizeof(e_cell), 4);
    E_CHECK_EQ_INT(sizeof(e_instance), 16);
}

E_TEST(palette_row_indexing)
{
    /* A packed LUT of 10-colour rows where the last fog level shares one row. */
    static e_color lut[E_SHADE_ROWS * 10];
    static uint16_t rows[E_SHADE_ROWS];
    e_palette pal;
    int k;
    memset(&pal, 0, sizeof(pal));
    for (k = 0; k < E_SHADE_ROWS; k++) {
        int unique = (E_FOG_LEVELS - 1) * E_LIGHT_LEVELS;
        rows[k] = (uint16_t)((k < unique ? k : unique) * 10);
    }
    pal.shade = lut;
    pal.rows = rows;
    pal.ncolors = 10;
    E_CHECK(e_palette_row(&pal, 0, 0) == lut);
    E_CHECK(e_palette_row(&pal, 0, 1) == lut + 10);
    E_CHECK(e_palette_row(&pal, 1, 0) == lut + E_LIGHT_LEVELS * 10);
    E_CHECK(e_palette_row(&pal, E_FOG_LEVELS - 1, 0) ==
            e_palette_row(&pal, E_FOG_LEVELS - 1, E_LIGHT_LEVELS - 1));
    E_CHECK(e_palette_row(&pal, E_FOG_LEVELS - 1, 3) ==
            lut + (E_FOG_LEVELS - 1) * E_LIGHT_LEVELS * 10);
    E_EXPECT_ASSERT(e_palette_row(&pal, E_FOG_LEVELS, 0));
}
