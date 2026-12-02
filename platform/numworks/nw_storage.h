/*
 * nw_storage.h - one record of the calculator's storage (where Epsilon keeps
 * the Python scripts), for the saved game (main_numworks.c).
 *
 * The official EADK has no file API. Three implementations, one per build:
 *   device    platform/numworks/storage/nw_storage.c: Epsilon's storage in
 *             RAM, found through the userland header (after NumWorks Extapp
 *             Storage); refuses to write whenever anything is unexpected.
 *             NOT TESTED on a calculator: see docs/devices.md.
 *   emulator  platform/numworks/emu/guest.c: no storage (read: none, write:
 *             refused).
 *   host      platform/numworks/sim/storage_sim.c: a file
 *             (EADK_SIM_SAVE, default tinyengine_sim.sav in the current
 *             directory).
 */
#ifndef NW_STORAGE_H
#define NW_STORAGE_H

#include <stdint.h>

/* The record of the saved game: not a Python script (.py), so the Python app
 * does not list it. */
#define NW_SAVE_RECORD "tinyengine.sav"

/* Copies at most `max` bytes of record `name` into buf: how many, or -1 when
 * there is no such record or no storage. */
int32_t nw_storage_read(const char *name, void *buf, uint32_t max);

/* Replaces record `name` with `len` bytes: 1 when written, 0 when nothing was
 * changed (no storage, not enough room, anything unexpected). */
int nw_storage_write(const char *name, const void *bytes, uint32_t len);

#endif /* NW_STORAGE_H */
