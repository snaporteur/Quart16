/*
 * casio_platform.h - the gint side of the add-in, used by the game loop
 * (main_casio.c) and by TinyBench (tinybench.c): the microsecond clock, the CPU
 * speed, the screen and the error messages. casio_platform.c also defines the
 * engine's platform hooks, e_platform_time_us(), e_assert_fail() and the saved
 * game's e_platform_save_write() / _read(): the file \\fls0\TESAVE.dat, through
 * BFile in the OS world (one write of even size; remove, then create).
 *
 * Screen. gint drives the whole 396x224 panel through one RGB565 VRAM
 * (gint_vram). The 320x222 engine frame is centred in it, at x 38..357 and
 * y 1..222. The engine draws each band straight into its place in the VRAM
 * (e_render_to with casio_band_target(), row stride DWIDTH), so
 * casio_present_band() has nothing to copy; dupdate() sends the VRAM to the
 * display once per frame, after the last band.
 *
 * Time. e_platform_time_us() is a free-running microsecond counter built on
 * the TMU that gint's profiler runs (<gint/prof.h> in gint after 2.11, or the
 * separate libprof with the CMake option TINYENGINE_LIBPROF). Without either,
 * it falls back to a 1 kHz gint timer, so the times have a 1 ms resolution.
 * Cycles = microseconds * CPU MHz (about 118 MHz without overclock).
 *
 * Overclock. Built with CASIO_OVERCLOCK (the default, CMake option
 * TINYENGINE_OVERCLOCK), the add-in runs the CPU at gint's CLOCK_SPEED_F5
 * (about 1.6x the default clock) while it is in front, and puts the default
 * speed back on EXIT and while the OS menu is open.
 */
#ifndef TINYENGINE_CASIO_PLATFORM_H
#define TINYENGINE_CASIO_PLATFORM_H

#include "e_engine.h"

#include <gint/display.h>

/* Top-left corner of the engine frame in the VRAM. */
#define CASIO_VIEW_X ((DWIDTH - E_SCREEN_W) / 2)   /* 38 */
#define CASIO_VIEW_Y ((DHEIGHT - E_SCREEN_H) / 2)  /* 1 */

/* Text colours on the black background. */
#define CASIO_TEXT_FG  C_WHITE
#define CASIO_TEXT_DIM C_RGB(16, 16, 16)

/* Starts the microsecond clock. Returns 0 when no timer is available; times
 * then stay at 0. */
int casio_clock_init(void);

/* Stops the clock and frees its timer. */
void casio_clock_quit(void);

/* clock_set_speed(speed), then re-reads the timer rate. */
void casio_set_speed(int speed);

/* The current CPU clock, in MHz. */
uint32_t casio_cpu_mhz(void);

/* Puts the CPU at the add-in's speed (CLOCK_SPEED_F5 with CASIO_OVERCLOCK). */
void casio_speed_enter(void);

/* Gives the OS its clock speed back (EXIT, OS menu). */
void casio_speed_leave(void);

/* The VRAM rows of the band at engine rows [y, y + h) (e_target_fn). */
e_color *casio_band_target(void *user, int y, int h, int *stride);

/* Present callback of e_render_to with casio_band_target. */
void casio_present_band(void *user, int y, int h, const e_color *pixels);

/* Full-screen message, shown at once; the lines may be NULL. The caller waits
 * with getkey(), which also handles MENU (back to the OS main menu). */
void casio_show_message(const char *title, const char *line1, const char *line2,
                        const char *footer);

#endif /* TINYENGINE_CASIO_PLATFORM_H */
