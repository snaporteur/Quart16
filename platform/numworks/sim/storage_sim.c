/*
 * storage_sim.c - the calculator's storage on the Mac (nw_storage.h), for the
 * host build of main_numworks.c: each record is a file. Host-only code (libc
 * I/O). The emulator's window links it too, but the emulated app has its own
 * (platform/numworks/emu/guest.c: no storage).
 *
 *   EADK_SIM_SAVE=PATH   the file of the saved game (default
 *                        tinyengine_sim.sav in the current directory).
 */
#include "../nw_storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The file of record `name`: only the saved game is kept. */
static const char *sim_path(const char *name)
{
    const char *env = getenv("EADK_SIM_SAVE");
    if (strcmp(name, NW_SAVE_RECORD) != 0) return NULL;
    return env != NULL && env[0] != '\0' ? env : "tinyengine_sim.sav";
}

int32_t nw_storage_read(const char *name, void *buf, uint32_t max)
{
    const char *path = sim_path(name);
    FILE *f = path != NULL ? fopen(path, "rb") : NULL;
    size_t n;
    if (f == NULL) return -1;
    n = fread(buf, 1, max, f);
    fclose(f);
    return (int32_t)n;
}

int nw_storage_write(const char *name, const void *bytes, uint32_t len)
{
    const char *path = sim_path(name);
    FILE *f = path != NULL ? fopen(path, "wb") : NULL;
    int ok;
    if (f == NULL) return 0;
    ok = fwrite(bytes, 1, len, f) == len;
    ok = fclose(f) == 0 && ok;
    return ok;
}
