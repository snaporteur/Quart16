/*
 * e_play_math.h - small fixed-point helpers shared by the gameplay modules.
 * Private to src/engine/play.
 */
#ifndef E_PLAY_MATH_H
#define E_PLAY_MATH_H

#include "e_math.h"

/* rate * dt for a rate in angle units per second. */
static E_INLINE int32_t e_play_angle_step(int32_t rate, e_fx dt)
{
    return (int32_t)(((int64_t)rate * dt) >> E_FX_SHIFT);
}

/* Fraction of the way to cover this update for an exponential lag of rate r:
 * r dt / (1 + r dt), in [0, 1). One division per call. */
static E_INLINE e_fx e_play_lag(e_fx rate, e_fx dt)
{
    e_fx x = e_fxmul(rate, dt);
    if (x <= 0) {
        return 0;
    }
    return e_fxdiv(x, E_FX_ONE + x);
}

/* a eased towards b by the fraction k. */
static E_INLINE e_fx e_play_towards(e_fx a, e_fx b, e_fx k)
{
    return a + e_fxmul(b - a, k);
}

/* Eases angle a towards b along the shortest way by the fraction k. */
static E_INLINE e_angle e_play_angle_towards(e_angle a, e_angle b, e_fx k)
{
    int32_t d = (int16_t)(e_angle)(b - a);
    return (e_angle)(a + (e_angle)(int32_t)(((int64_t)d * k) >> E_FX_SHIFT));
}

/* v moved towards `to` by at most `step` (>= 0). */
static E_INLINE e_fx e_play_approach(e_fx v, e_fx to, e_fx step)
{
    if (v < to) {
        return e_fxmin(v + step, to);
    }
    return e_fxmax(v - step, to);
}

#endif /* E_PLAY_MATH_H */
