/*
 * timing.h - time model of the NumWorks N0120 (STM32H725, Cortex-M7), used by
 * the emulator's QEMU plugin (plugin.c). Host code.
 *
 * The plugin executes the real device code and reports what runs: blocks of
 * instructions, data accesses and EADK calls. The model turns them into CPU
 * cycles:
 *   - core: in-order, dual-issue pipeline, register dependencies, load latency,
 *     slow divisions and multi-register transfers;
 *   - branches: a small predictor and a return stack;
 *   - caches: 32 KB instruction (2-way) and 32 KB data (4-way), 32-byte lines;
 *   - memories behind them: the external flash (latency + bandwidth, cheaper
 *     when the lines follow each other) and the internal RAM;
 *   - the screen: a fixed time per pixel, the CPU waiting for it;
 *   - the OS: a fixed time per call.
 * It is an approximation, not a cycle-exact Cortex-M7: every number below is a
 * parameter, one factor calibrates the CPU time on the fps seen on a
 * calculator, and only a precise measure there can confirm them
 * (platform/numworks/README.md, "How close to the calculator").
 */
#ifndef NWEMU_TIMING_H
#define NWEMU_TIMING_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Hardware parameters; nw_timing_defaults() gives the values and their source. */
typedef struct {
    double cpu_mhz;             /* CPU clock */
    double flash_mbps;          /* external flash, sustained read, MB/s */
    double flash_latency_ns;    /* external flash, start of a non-sequential read */
    double ram_latency_ns;      /* internal RAM, one cache line fill */
    double lcd_pixel_ns;        /* screen, one RGB565 pixel written */
    double os_call_ns;          /* fixed cost of one EADK call */
    double cpu_factor;          /* calibration: multiplies the time of the
                                   instructions, branches and cache misses */
} nw_hw;

void nw_timing_defaults(nw_hw *hw);

/* Sets one parameter by name (cpu_mhz, flash_mbps, flash_latency_ns,
 * ram_latency_ns, lcd_pixel_ns, os_call_ns, cpu_factor). Returns 0 for an
 * unknown name or a value that is not > 0. */
int nw_timing_set(nw_hw *hw, const char *name, const char *value);

void nw_timing_init(const nw_hw *hw);

/* A translated block of device code. Opaque, never freed. */
typedef struct nw_block nw_block;

/* One instruction of a block being translated. */
typedef struct {
    uint32_t addr;
    uint8_t size;               /* 2 or 4 */
    uint8_t bytes[4];
} nw_insn;

/* Decodes a block and computes its core cycles. */
nw_block *nw_timing_translate(const nw_insn *insns, size_t n);

/* The block starts executing. */
void nw_timing_exec(nw_block *b);

/* A data access of the device code. flash != 0 for the external flash. */
void nw_timing_data(uint32_t addr, unsigned size, int store, int flash);

/* An EADK call that writes `pixels` to the screen (0 for the others). */
void nw_timing_os_call(uint64_t pixels);

/* The app sleeps. */
void nw_timing_sleep_ns(uint64_t ns);

/* Emulated time since the start. */
uint64_t nw_timing_ns(void);

/* One call per frame (keyboard scan); frames before `first` are not counted. */
void nw_timing_frame(uint64_t first);

/* Per-frame report. */
void nw_timing_report(FILE *out);

#endif /* NWEMU_TIMING_H */
