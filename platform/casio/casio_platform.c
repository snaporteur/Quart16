/* casio_platform.c - clock, CPU speed, screen and errors of the Casio add-in
 * (see casio_platform.h). */
#include "casio_platform.h"
#include "frontend.h"

#include <gint/keyboard.h>
#include <gint/clock.h>
#include <gint/bfile.h>
#include <gint/gint.h>

#include <string.h>

#if defined(__has_include)
#  if __has_include(<gint/prof.h>)
#    include <gint/prof.h>
#    define CASIO_CLOCK_PROF 1
#  endif
#endif
#if !defined(CASIO_CLOCK_PROF) && defined(E_CASIO_LIBPROF)
#  include <libprof.h>
#  define CASIO_CLOCK_PROF 1
#endif
#if !defined(CASIO_CLOCK_PROF)
#  include <gint/timer.h>
#  include <gint/defs/call.h>
#endif

E_STATIC_ASSERT(DWIDTH >= E_SCREEN_W && DHEIGHT >= E_SCREEN_H, casio_frame_fits_vram);

/* ------------------------------------------------------------------------- */
/* Time                                                                      */
/* ------------------------------------------------------------------------- */

#if defined(CASIO_CLOCK_PROF)

/* The profiler's TMU counts down from 0xffffffff at Pphi/4 and wraps. We
 * accumulate elapsed ticks in 32.32 fixed-point microseconds, so the result
 * wraps cleanly at 2^32 us as e_platform_time_us() requires. The counter must
 * be read at least every 2^32 ticks (about 9 minutes), which the frame loop
 * does. */
static uint64_t clock_us_per_tick_q32;
static uint64_t clock_acc_q32;
static uint32_t clock_last_tcnt;

int casio_clock_init(void)
{
    prof_t probe;

    if (prof_init() != 0) {
        return 0;
    }
    /* Ask prof_time() for the length of 2^30 ticks: this gives the tick rate
     * at the current clock settings without hard-coding the prescaler. */
    probe = prof_make();
    probe.elapsed = (uint32_t)1 << 30;
    clock_us_per_tick_q32 = (uint64_t)prof_time(probe) << 2;
    clock_last_tcnt = *prof_tcnt;
    return 1;
}

void casio_clock_quit(void)
{
    prof_quit();
}

uint32_t e_platform_time_us(void)
{
    uint32_t now = *prof_tcnt;
    uint32_t ticks = clock_last_tcnt - now;   /* the counter goes down */

    clock_last_tcnt = now;
    clock_acc_q32 += (uint64_t)ticks * clock_us_per_tick_q32;
    return (uint32_t)(clock_acc_q32 >> 32);
}

#else /* 1 kHz timer fallback */

static volatile int clock_ms;
static int clock_timer = -1;

int casio_clock_init(void)
{
    clock_timer = timer_configure(TIMER_ANY, 1000, GINT_CALL_INC(&clock_ms));
    if (clock_timer < 0) {
        return 0;
    }
    timer_start(clock_timer);
    return 1;
}

void casio_clock_quit(void)
{
    if (clock_timer >= 0) {
        timer_stop(clock_timer);
    }
}

uint32_t e_platform_time_us(void)
{
    return (uint32_t)clock_ms * 1000u;
}

#endif

/* Re-reads the timer rate after a CPU clock change (clock_set_speed changes
 * the peripheral clock that the timers count, so the old rate would make every
 * time, the overlay and the game's dt wrong). e_platform_time_us() keeps
 * counting from where it was. */
static void clock_resync(void)
{
    casio_clock_quit();
    casio_clock_init();
}

/* ------------------------------------------------------------------------- */
/* CPU speed                                                                 */
/* ------------------------------------------------------------------------- */

#if defined(CASIO_OVERCLOCK)
static int speed_saved = CLOCK_SPEED_DEFAULT;   /* the OS's, while overclocked */
#endif

void casio_set_speed(int speed)
{
    clock_set_speed(speed);
    clock_resync();
}

uint32_t casio_cpu_mhz(void)
{
    return (uint32_t)clock_freq()->Iphi_f / 1000000u;
}

void casio_speed_enter(void)
{
#if defined(CASIO_OVERCLOCK)
    speed_saved = clock_get_speed();
    if (speed_saved < CLOCK_SPEED_F1 || speed_saved > CLOCK_SPEED_F5) {
        speed_saved = CLOCK_SPEED_DEFAULT;
    }
    casio_set_speed(CLOCK_SPEED_F5);
#endif
}

void casio_speed_leave(void)
{
#if defined(CASIO_OVERCLOCK)
    casio_set_speed(speed_saved);
#endif
}

/* ------------------------------------------------------------------------- */
/* Bands: drawn straight into the VRAM                                       */
/* ------------------------------------------------------------------------- */

/* gint_vram is read at every band, not cached: with triple buffering it changes
 * after each dupdate() (off by default since gint 2.8). The engine writes only
 * the 320 x h rectangle, so the overlay in the side margins is never touched. */
e_color *casio_band_target(void *user, int y, int h, int *stride)
{
    (void)user;
    (void)h;
    *stride = DWIDTH;
    return (e_color *)gint_vram + (CASIO_VIEW_Y + y) * DWIDTH + CASIO_VIEW_X;
}

/* The band is already in the VRAM (pixels is casio_band_target's pointer); a
 * band the engine drew into its own buffer (casio_band_target never returns
 * NULL, so only as a safety net) is copied. */
void casio_present_band(void *user, int y, int h, const e_color *pixels)
{
    uint16_t *dst = gint_vram + (CASIO_VIEW_Y + y) * DWIDTH + CASIO_VIEW_X;
    int row;

    (void)user;
    if (pixels == dst) {
        return;
    }
    for (row = 0; row < h; ++row) {
        memcpy(dst, pixels, E_SCREEN_W * sizeof(e_color));
        dst += DWIDTH;
        pixels += E_SCREEN_W;
    }
}

/* ------------------------------------------------------------------------- */
/* Errors                                                                    */
/* ------------------------------------------------------------------------- */

void casio_show_message(const char *title, const char *line1, const char *line2,
                        const char *footer)
{
    dclear(C_BLACK);
    dtext(8, 8, C_RED, title);
    if (line1 != NULL) {
        dtext(8, 28, CASIO_TEXT_FG, line1);
    }
    if (line2 != NULL) {
        dtext(8, 44, CASIO_TEXT_FG, line2);
    }
    dtext(8, 72, CASIO_TEXT_DIM, footer);
    dupdate();
}

/* ------------------------------------------------------------------------- */
/* Saved game: one file of the storage memory, through BFile in the OS world  */
/* ------------------------------------------------------------------------- */

/* \\fls0\TESAVE.dat */
static const uint16_t casio_save_path[] = { '\\', '\\', 'f', 'l', 's', '0', '\\', 'T', 'E',
                                            'S',  'A',  'V', 'E', '.', 'd', 'a', 't', 0 };

/* What the OS-world calls work on. */
static struct {
    const void *bytes;
    void       *buf;
    int         len;
} casio_save;

/* One write of the whole blob, of even size: remove, create, write. */
static int casio_save_os_write(void)
{
    int size = casio_save.len, fd, rc;
    BFile_Remove(casio_save_path);
    if (BFile_Create(casio_save_path, BFile_File, &size) < 0) return -1;
    fd = BFile_Open(casio_save_path, BFile_WriteOnly);
    if (fd < 0) return -2;
    rc = BFile_Write(fd, casio_save.bytes, casio_save.len);
    BFile_Close(fd);
    return rc < 0 ? -3 : 0;
}

/* Reads at most len bytes from the start: how many, or -1. */
static int casio_save_os_read(void)
{
    int fd = BFile_Open(casio_save_path, BFile_ReadOnly), size, rc;
    if (fd < 0) return -1;
    size = BFile_Size(fd);
    if (size > casio_save.len) size = casio_save.len;
    rc = size > 0 ? BFile_Read(fd, casio_save.buf, size, 0) : -1;
    BFile_Close(fd);
    return rc < 0 ? -1 : size;
}

int e_platform_save_write(const void *bytes, uint32_t len)
{
    if ((len & 1u) != 0 || len > 0x7FFFFFFFu) return 0;   /* BFile writes even sizes */
    casio_save.bytes = bytes;
    casio_save.len = (int)len;
    return gint_world_switch(GINT_CALL(casio_save_os_write)) == 0;
}

int32_t e_platform_save_read(void *buf, uint32_t max)
{
    casio_save.buf = buf;
    casio_save.len = max > 0x7FFFFFFFu ? 0x7FFFFFFF : (int)max;
    return gint_world_switch(GINT_CALL(casio_save_os_read));
}

void e_assert_fail(const char *expr, const char *file, int line)
{
    char where[96];
    size_t n = strlen(file);
    char *p;

    /* Keep the end of the path, which names the file. */
    if (n > sizeof(where) - 16u) {
        file += n - (sizeof(where) - 16u);
    }
    p = fe_put_s(where, file);
    *p++ = ':';
    p = fe_put_u(p, (uint32_t)line);
    *p = '\0';

    casio_show_message("tinyengine: assertion failed", expr, where, "Press MENU to leave.");
    for (;;) {
        getkey();   /* MENU goes back to the OS; nothing else returns */
    }
}
