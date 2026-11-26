/*
 * e_types.h - base types and compiler helpers shared by the whole engine.
 *
 * Contract header (task T0). Every other engine file includes it, directly or
 * through e_engine.h. It must stay plain C99: compiler extensions are only used
 * behind the macros below, with a portable fallback.
 *
 * Contents:
 *   - compiler helpers: E_INLINE, E_HOT, E_LIKELY / E_UNLIKELY, E_ALIGNED,
 *     E_UNUSED, E_ARRAY_COUNT;
 *   - E_STATIC_ASSERT (C99 compatible) and E_ASSERT (debug only);
 *   - e_fx, the 16.16 fixed-point scalar, with the minimal scalar operations
 *     (the vector maths and the LUT-based functions live in e_math.h, task T1);
 *   - e_color (RGB565) and e_angle (16-bit binary angle).
 */
#ifndef E_TYPES_H
#define E_TYPES_H

#include <stdint.h>
#include <stddef.h>

/* ------------------------------------------------------------------------- */
/* Compiler helpers                                                          */
/* ------------------------------------------------------------------------- */

#if defined(__GNUC__) || defined(__clang__)
#  define E_GNUC 1
#else
#  define E_GNUC 0
#endif

#if defined(__has_attribute)
#  define E_HAS_ATTRIBUTE(x) __has_attribute(x)
#else
#  define E_HAS_ATTRIBUTE(x) 0
#endif

/* Force inlining of small hot helpers. Use as `static E_INLINE`. */
#if E_GNUC
#  define E_INLINE inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#  define E_INLINE __forceinline
#else
#  define E_INLINE inline
#endif

/* Mark a function as hot (optimised harder, grouped with other hot code). */
#if E_GNUC && E_HAS_ATTRIBUTE(hot)
#  define E_HOT __attribute__((hot))
#else
#  define E_HOT
#endif

/* Branch prediction hints. The argument is evaluated once, as a boolean. */
#if E_GNUC
#  define E_LIKELY(x)   __builtin_expect(!!(x), 1)
#  define E_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#  define E_LIKELY(x)   (!!(x))
#  define E_UNLIKELY(x) (!!(x))
#endif

/* Count leading zeros of a non-zero uint32_t (used by e_math.h, which falls
 * back to portable code when this is not defined). */
#if E_GNUC
#  define E_CLZ32(x) __builtin_clz(x)
#endif

/* Alignment of a variable or struct, in bytes (power of two). */
#if E_GNUC
#  define E_ALIGNED(n) __attribute__((aligned(n)))
#elif defined(_MSC_VER)
#  define E_ALIGNED(n) __declspec(align(n))
#else
#  define E_ALIGNED(n)
#endif

/* Weak definition: a default the platform may replace with its own. Used for
 * the hooks in e_hooks.c. Put the replacement in an object file that is linked
 * directly (not in a static library), or the linker may keep the default. */
#if E_GNUC && E_HAS_ATTRIBUTE(weak)
#  define E_WEAK __attribute__((weak))
#  define E_HAS_WEAK 1
#else
#  define E_WEAK
#  define E_HAS_WEAK 0
#endif

/* Silence "unused parameter / variable" warnings. */
#define E_UNUSED(x) ((void)(x))

/* Number of elements of a true array (not a pointer). */
#define E_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* ------------------------------------------------------------------------- */
/* Assertions                                                                */
/* ------------------------------------------------------------------------- */

/*
 * E_STATIC_ASSERT(cond, msg): compile-time check, usable at file or block scope.
 * `msg` is an identifier that shows up in the error, e.g.
 *     E_STATIC_ASSERT(sizeof(e_cell) == 4, e_cell_is_4_bytes);
 * It declares an extern array of size 1 (or -1 when the condition is false), so
 * it emits no code or data, and repeating the same `msg` is harmless.
 */
#define E_STATIC_ASSERT(cond, msg) \
    extern char e_static_assert_##msg[(cond) ? 1 : -1]

/*
 * Runtime assertion hook. The engine calls it when an E_ASSERT fails (only in
 * builds that define E_DEBUG). e_hooks.c provides a weak default that traps;
 * the platform (main.c, the device front-ends, tests/e_test.h) may define its
 * own to print the message. It should not return.
 */
void e_assert_fail(const char *expr, const char *file, int line);

/*
 * E_ASSERT(cond): checked only when E_DEBUG is defined (Debug builds and all
 * unit tests). In release builds it compiles to nothing and `cond` is not
 * evaluated, so it must have no side effects.
 */
#if defined(E_DEBUG)
#  define E_ASSERT(cond) \
    (E_LIKELY(cond) ? (void)0 : e_assert_fail(#cond, __FILE__, __LINE__))
#else
#  define E_ASSERT(cond) ((void)0)
#endif

/* E_FAIL(msg): unconditional assertion failure with a message (a string
 * literal), for "should never happen" branches. Debug builds only, like
 * E_ASSERT. Unlike E_ASSERT(!"msg") it does not convert a string to a bool,
 * so it stays clean with -Wstring-conversion. */
#if defined(E_DEBUG)
#  define E_FAIL(msg) e_assert_fail((msg), __FILE__, __LINE__)
#else
#  define E_FAIL(msg) ((void)0)
#endif

/* ------------------------------------------------------------------------- */
/* e_fx: signed 16.16 fixed point                                            */
/* ------------------------------------------------------------------------- */

/*
 * The engine never uses float or double (the Casio SH4A has no FPU). All
 * real-valued quantities are e_fx: 16 integer bits, 16 fractional bits.
 * Range about +-32768, resolution 1/65536 (~0.000015). World distances are in
 * metres, so e_fx covers +-32 km with 0.015 mm precision.
 */
typedef int32_t e_fx;

#define E_FX_SHIFT 16
#define E_FX_ONE   ((e_fx)1 << E_FX_SHIFT)        /* 1.0 */
#define E_FX_HALF  ((e_fx)1 << (E_FX_SHIFT - 1))  /* 0.5 */
#define E_FX_MAX   ((e_fx)INT32_MAX)
#define E_FX_MIN   ((e_fx)INT32_MIN)

/* Integer constant -> e_fx, e.g. E_FX(3) == 3.0. Valid for |x| < 32768.
 * Multiplies instead of shifting so negative values are well defined. */
#define E_FX(x) ((e_fx)((x) * E_FX_ONE))

/* Compile-time fraction num/den -> e_fx, integer maths only, truncated toward
 * zero. E_FX_FRAC(1, 4) == 0.25, E_FX_FRAC(-3, 2) == -1.5. It is a constant
 * expression when num and den are, so it can initialise static data. */
#define E_FX_FRAC(num, den) \
    ((e_fx)(((int64_t)(num) * E_FX_ONE) / (int64_t)(den)))

/* e_fx -> integer, rounding toward minus infinity (floor). Relies on an
 * arithmetic right shift of negative values, which every target compiler
 * (GCC, clang) does. */
#define E_FX_INT(x) ((int32_t)((x) >> E_FX_SHIFT))

/* e_fx -> integer, rounded to nearest (halves round up). */
#define E_FX_ROUND(x) ((int32_t)(((x) + E_FX_HALF) >> E_FX_SHIFT))

/* Fractional part of a non-negative e_fx. */
#define E_FX_FRACT(x) ((x) & (E_FX_ONE - 1))

/*
 * a * b with a 64-bit intermediate, rounded toward minus infinity.
 * The result must fit in e_fx (no saturation; see e_math.h for that).
 * On the SH4 this compiles to a dmuls.l (32x32 -> 64), so it is cheap.
 */
static E_INLINE e_fx e_fxmul(e_fx a, e_fx b)
{
    return (e_fx)(((int64_t)a * (int64_t)b) >> E_FX_SHIFT);
}

/*
 * a / b with a 64-bit intermediate, truncated toward zero (C division).
 * b must not be 0 (asserted in debug). The quotient must fit in e_fx.
 * This is a 64-bit division: slow on the SH4 and the Cortex-M7. Never use it
 * per pixel; hot code uses the reciprocal LUT of e_math.h instead.
 */
static E_INLINE e_fx e_fxdiv(e_fx a, e_fx b)
{
    E_ASSERT(b != 0);
    return (e_fx)(((int64_t)a * E_FX_ONE) / (int64_t)b);
}

/* ------------------------------------------------------------------------- */
/* e_color: RGB565                                                           */
/* ------------------------------------------------------------------------- */

/* One pixel as the screens of both calculators expect it:
 * bits 15-11 red, 10-5 green, 4-0 blue. */
typedef uint16_t e_color;

/* 8-bit components (0-255) -> RGB565. A constant expression for constants. */
#define E_RGB(r, g, b)                              \
    ((e_color)(((((uint32_t)(r)) & 0xF8u) << 8) |   \
               ((((uint32_t)(g)) & 0xFCu) << 3) |   \
               ((((uint32_t)(b)) & 0xFFu) >> 3)))

/* RGB565 -> 8-bit components, with the low bits filled by bit replication so
 * that 0x1F maps to 255 (used by the desktop front-end and the tools). */
#define E_COLOR_R8(c) \
    ((uint8_t)(((((uint32_t)(c) >> 11) & 0x1Fu) << 3) | (((uint32_t)(c) >> 13) & 0x07u)))
#define E_COLOR_G8(c) \
    ((uint8_t)(((((uint32_t)(c) >> 5) & 0x3Fu) << 2) | (((uint32_t)(c) >> 9) & 0x03u)))
#define E_COLOR_B8(c) \
    ((uint8_t)((((uint32_t)(c) & 0x1Fu) << 3) | (((uint32_t)(c) >> 2) & 0x07u)))

/* ------------------------------------------------------------------------- */
/* e_angle: binary angle                                                     */
/* ------------------------------------------------------------------------- */

/*
 * 65536 units = one full turn, so wrapping is free (uint16_t overflow) and the
 * top bits index the sin/cos LUT of e_math.h directly.
 * Yaw convention (world is right-handed, Y up, see e_assets.h): a positive
 * angle turns counter-clockwise when seen from above.
 */
typedef uint16_t e_angle;

#define E_ANGLE_QUARTER ((e_angle)0x4000u)  /*  90 degrees */
#define E_ANGLE_HALF    ((e_angle)0x8000u)  /* 180 degrees */
#define E_ANGLE_3QUARTER ((e_angle)0xC000u) /* 270 degrees */

/* Integer degrees -> e_angle (constant expression for constants). Negative
 * values and values >= 360 wrap. Valid for |d| < 32768. */
#define E_ANGLE_DEG(d) ((e_angle)(((int32_t)(d) * 65536) / 360))

#endif /* E_TYPES_H */
