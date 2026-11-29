/*
 * nwemu.h - contract of the NumWorks N0120 emulator, shared by its three parts:
 *
 *   guest.c   runs inside QEMU (Cortex-M7): startup code and the EADK calls;
 *   plugin.c  QEMU TCG plugin: counts the cycles of the guest code (timing.c)
 *             and serves the EADK calls;
 *   host.c    macOS process: the window, the keys and the screenshots, built on
 *             sim/eadk_sim.c.
 *
 * guest -> plugin: the guest fills nw_mailbox, then writes its `op` field; the
 * plugin acts during that store. plugin -> host: an nw_msg header and `len`
 * payload bytes on a pipe; only NW_OP_KEYS is answered (8 bytes, the keys).
 *
 * The memory map below is also written in guest.ld: change both together.
 */
#ifndef NWEMU_H
#define NWEMU_H

#include <stdint.h>

/* Device code and constants (the external flash of the calculator). */
#define NW_FLASH_END      0x00300000u
/* Emulator-only code (startup, EADK calls): the OS of the calculator. Its
 * instructions and accesses are not timed; its calls have a fixed cost. */
#define NW_OS_BASE        0x00300000u
#define NW_OS_END         0x00400000u
/* External-app RAM: guest.ld limits .data + .bss to NW_RAM_LENGTH (CMake:
 * E_NUMWORKS_RAM_LENGTH). */
#define NW_RAM_BASE       0x20000000u
/* Stack (the OS's on the calculator, so outside the app RAM). */
#define NW_STACK_TOP      0x20200000u
#define NW_STACK_SIZE     0x00008000u
#define NW_STACK_BASE     (NW_STACK_TOP - NW_STACK_SIZE)
/* Mailbox of the EADK calls. */
#define NW_MAILBOX        0x60000000u

enum {
    NW_OP_PUSH_RECT = 1,   /* arg: x|y<<16, w|h<<16, pixels */
    NW_OP_PUSH_UNIFORM,    /* arg: x|y<<16, w|h<<16, color */
    NW_OP_PULL_RECT,       /* arg: x|y<<16, w|h<<16, pixels (written back) */
    NW_OP_DRAW_STRING,     /* arg: text, x|y<<16, large, fg, bg */
    NW_OP_VBLANK,
    NW_OP_KEYS,            /* ret: 64-bit key state; one call = one frame */
    NW_OP_MILLIS,          /* ret: 64-bit emulated milliseconds */
    NW_OP_SLEEP_US,        /* arg: microseconds */
    NW_OP_RANDOM,          /* ret[0] */
    NW_OP_EXIT,            /* arg: exit code of main() */
    NW_OP_FAULT            /* arg: stacked pc, CFSR, fault address */
};

typedef struct {
    uint32_t arg[6];
    uint32_t ret[2];
    uint32_t op;           /* written last: triggers the call */
} nw_mailbox;

/* plugin -> host message. */
typedef struct {
    uint32_t op;           /* NW_OP_* */
    uint32_t len;          /* payload bytes that follow */
    uint32_t arg[5];       /* copies of the mailbox arguments */
    uint32_t reserved;
    uint64_t time_ns;      /* emulated time since the app started */
} nw_msg;

#endif /* NWEMU_H */
