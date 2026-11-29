/*
 * frontend.h - code shared by the calculator front-ends (main_numworks.c and
 * the Casio add-in): the engine time step, and text formatting without printf.
 */
#ifndef TINYENGINE_FRONTEND_H
#define TINYENGINE_FRONTEND_H

#include "e_engine.h"

/* Engine time step of a frame that lasted frame_us microseconds, in e_fx
 * seconds, clamped to 0.1 s so that a stall does not make the game jump.
 * no_clock_dt is returned when frame_us is 0 (no clock, or a frame shorter than
 * its resolution). */
e_fx fe_frame_dt(uint32_t frame_us, e_fx no_clock_dt);

/* The writers below write at p and return the end; none adds a terminator, and
 * the caller provides the room. */

/* v in decimal: at most 10 characters. */
char *fe_put_u(char *p, uint32_t v);

/* v10 / 10 with one decimal ("12.3"): at most 11 characters. */
char *fe_put_tenths(char *p, uint32_t v10);

/* The string s. */
char *fe_put_s(char *p, const char *s);

/* "data version <data>, engine <E_ASSETS_VERSION>", to explain a failed
 * e_init: at most 40 characters. */
char *fe_put_versions(char *p, uint32_t data_version);

#endif /* TINYENGINE_FRONTEND_H */
