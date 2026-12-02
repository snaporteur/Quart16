/*
 * guest.c - the emulated calculator's "OS", built for Cortex-M7 and linked with
 * the device objects of the app (emulator only, never installed).
 *
 * It holds the vector table, the startup code and the EADK functions that
 * main_numworks.c calls, with the signatures of nwlink's eadk.h. Each call
 * goes to the QEMU plugin through the mailbox (nwemu.h). guest.ld places all of
 * this file at NW_OS_BASE, where nothing is timed: the plugin charges each call
 * a fixed OS cost instead.
 *
 * It must not call memcpy/memset (those live in the timed flash region).
 */
#include <eadk.h>

#include "nwemu.h"
#include "nw_storage.h"

#define MAILBOX ((volatile nw_mailbox *)NW_MAILBOX)

extern int main(int argc, char *argv[]);
extern uint32_t _data_load[], _data_start[], _data_end[];
extern uint32_t _bss_start[], _bss_end[];

static void call(uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                 uint32_t a4)
{
    MAILBOX->arg[0] = a0;
    MAILBOX->arg[1] = a1;
    MAILBOX->arg[2] = a2;
    MAILBOX->arg[3] = a3;
    MAILBOX->arg[4] = a4;
    __asm__ volatile("" ::: "memory");   /* the pixels are in memory */
    MAILBOX->op = op;
    __asm__ volatile("" ::: "memory");
}

static uint64_t result64(void)
{
    uint64_t lo = MAILBOX->ret[0];
    uint64_t hi = MAILBOX->ret[1];

    return lo | (hi << 32);
}

static uint32_t pack(uint16_t lo, uint16_t hi)
{
    return (uint32_t)lo | ((uint32_t)hi << 16);
}

/* ------------------------------------------------------------------------- */
/* EADK                                                                      */
/* ------------------------------------------------------------------------- */

void eadk_display_push_rect(eadk_rect_t r, const eadk_color_t *pixels)
{
    call(NW_OP_PUSH_RECT, pack(r.x, r.y), pack(r.width, r.height),
         (uint32_t)pixels, 0, 0);
}

void eadk_display_push_rect_uniform(eadk_rect_t r, eadk_color_t color)
{
    call(NW_OP_PUSH_UNIFORM, pack(r.x, r.y), pack(r.width, r.height), color, 0, 0);
}

void eadk_display_pull_rect(eadk_rect_t r, eadk_color_t *pixels)
{
    call(NW_OP_PULL_RECT, pack(r.x, r.y), pack(r.width, r.height),
         (uint32_t)pixels, 0, 0);
}

bool eadk_display_wait_for_vblank(void)
{
    call(NW_OP_VBLANK, 0, 0, 0, 0, 0);
    return true;
}

void eadk_display_draw_string(const char *text, eadk_point_t p, bool large_font,
                              eadk_color_t fg, eadk_color_t bg)
{
    call(NW_OP_DRAW_STRING, (uint32_t)text, pack(p.x, p.y), large_font, fg, bg);
}

__attribute__((noreturn)) static void stop(void)
{
    for (;;) {
    }
}

/* A scan that saw Home: the next eadk_event_get ends the app, as Epsilon's
 * kernel does. Kept in the word below the stack, outside the app's RAM,
 * which main_numworks.c clears in between (a static of guest.c is in that
 * RAM); the plugin does not watch the accesses of guest.c. */
#define home_seen (*(volatile uint32_t *)(NW_STACK_BASE - 4u))

eadk_keyboard_state_t eadk_keyboard_scan(void)
{
    eadk_keyboard_state_t keys;

    call(NW_OP_KEYS, 0, 0, 0, 0, 0);
    keys = result64();
    if (eadk_keyboard_key_down(keys, eadk_key_home)) {
        home_seen = 1;
    }
    return keys;
}

/* The app calls it once a frame so that Epsilon's kernel takes Home: after a
 * scan that saw Home, it ends the app here too. No event is used. */
eadk_event_t eadk_event_get(int32_t *timeout)
{
    (void)timeout;
    if (home_seen) {
        call(NW_OP_EXIT, 0, 0, 0, 0, 0);
        stop();
    }
    return 0;
}

uint64_t eadk_timing_millis(void)
{
    call(NW_OP_MILLIS, 0, 0, 0, 0, 0);
    return result64();
}

void eadk_timing_usleep(uint32_t us)
{
    call(NW_OP_SLEEP_US, us, 0, 0, 0, 0);
}

void eadk_timing_msleep(uint32_t ms)
{
    call(NW_OP_SLEEP_US, ms * 1000u, 0, 0, 0, 0);
}

bool eadk_usb_is_plugged(void)
{
    return false;
}

uint32_t eadk_random(void)
{
    call(NW_OP_RANDOM, 0, 0, 0, 0, 0);
    return MAILBOX->ret[0];
}

/* ------------------------------------------------------------------------- */
/* Storage: the emulated calculator has none                                 */
/* ------------------------------------------------------------------------- */

int32_t nw_storage_read(const char *name, void *buf, uint32_t max)
{
    (void)name;
    (void)buf;
    (void)max;
    return -1;
}

int nw_storage_write(const char *name, const void *bytes, uint32_t len)
{
    (void)name;
    (void)bytes;
    (void)len;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Startup and faults                                                        */
/* ------------------------------------------------------------------------- */


__attribute__((noreturn)) void nw_reset(void)
{
    volatile uint32_t *cpacr = (volatile uint32_t *)0xE000ED88u;
    volatile uint32_t *d;
    const uint32_t *s;

    *cpacr |= 0xFu << 20;   /* enable the FPU: the app is built hard-float */
    __asm__ volatile("dsb\n isb");

    for (d = _data_start, s = _data_load; d < _data_end; d++, s++) {
        *d = *s;
    }
    for (d = _bss_start; d < _bss_end; d++) {
        *d = 0;
    }
    call(NW_OP_EXIT, (uint32_t)main(0, 0), 0, 0, 0, 0);
    stop();
}

__attribute__((used, noreturn)) static void fault_report(const uint32_t *frame)
{
    uint32_t cfsr = *(volatile uint32_t *)0xE000ED28u;
    uint32_t bfar = *(volatile uint32_t *)0xE000ED38u;

    call(NW_OP_FAULT, frame[6], cfsr, bfar, 0, 0);
    stop();
}

/* Resets the stack first: a stack overflow must still be reported. */
__attribute__((naked)) static void nw_fault(void)
{
    __asm__ volatile("mrs r0, msp\n"
                     "ldr r1, =%c0\n"
                     "msr msp, r1\n"
                     "b fault_report\n"
                     :: "i"(NW_STACK_TOP - 64u));
}

typedef void (*handler)(void);

__attribute__((section(".vectors"), used))
static const handler vectors[16] = {
    (handler)NW_STACK_TOP, (handler)nw_reset,
    nw_fault, /* NMI */
    nw_fault, /* HardFault */
    nw_fault, /* MemManage */
    nw_fault, /* BusFault */
    nw_fault, /* UsageFault */
};
