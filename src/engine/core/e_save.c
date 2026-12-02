/*
 * e_save.c - the blob of a saved game (e_save.h). Integers only; the blob lives
 * in the frame arena for the time of one call.
 */
#include "e_save.h"
#include "e_engine.h"
#include "e_memory.h"

#include <string.h>

/* Offsets in the header. */
#define SAVE_AT_FORMAT 4u
#define SAVE_AT_NPARTS 6u
#define SAVE_AT_HASH   8u
#define SAVE_AT_SIZE   12u
#define SAVE_AT_CRC    16u
E_STATIC_ASSERT(SAVE_AT_CRC + 4u == E_SAVE_HEADER, the_header_ends_with_its_crc);

/* Tag and length before each part. */
#define SAVE_PART_HEAD 8u
/* Largest part. */
#define SAVE_PART_MAX  65535u

static uint32_t save_pad4(uint32_t n)
{
    return (n + 3u) & ~3u;
}

static void save_put32(uint8_t *p, uint32_t v)
{
    memcpy(p, &v, 4);
}

static void save_put16(uint8_t *p, uint16_t v)
{
    memcpy(p, &v, 2);
}

static uint32_t save_get32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint16_t save_get16(const uint8_t *p)
{
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}

/* CRC-32 of p[0..n) continued from `crc` (not inverted). */
static uint32_t save_crc_run(uint32_t crc, const uint8_t *p, uint32_t n)
{
    uint32_t i;
    int k;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc;
}

uint32_t e_save_crc32(const uint8_t *p, uint32_t n)
{
    return ~save_crc_run(0xFFFFFFFFu, p, n);
}

/* CRC-32 of a blob of `size` bytes, its CRC field left out. */
static uint32_t save_crc(const uint8_t *blob, uint32_t size)
{
    uint32_t crc = save_crc_run(0xFFFFFFFFu, blob, SAVE_AT_CRC);
    return ~save_crc_run(crc, blob + E_SAVE_HEADER, size - E_SAVE_HEADER);
}

uint32_t e_save_size(e_engine *e, const e_save_config *cfg)
{
    uint32_t n = E_SAVE_HEADER;
    int k;
    for (k = 0; k < cfg->nparts; k++) {
        n += SAVE_PART_HEAD + save_pad4(cfg->parts[k]->size(e));
    }
    return n;
}

int e_save_write(e_engine *e, const e_save_config *cfg)
{
    e_arena *arena = e_mem_frame();
    size_t mark = e_arena_mark(arena);
    uint32_t size = e_save_size(e, cfg), at = E_SAVE_HEADER;
    uint8_t *blob = (uint8_t *)e_arena_alloc_aligned(arena, size, 4);
    int k, ok;
    if (blob == NULL) return E_SAVE_NO_ROOM;
    memset(blob, 0, size);
    save_put32(blob, E_SAVE_MAGIC);
    save_put16(blob + SAVE_AT_FORMAT, (uint16_t)E_SAVE_FORMAT);
    save_put16(blob + SAVE_AT_NPARTS, (uint16_t)cfg->nparts);
    save_put32(blob + SAVE_AT_HASH, cfg->data_hash);
    save_put32(blob + SAVE_AT_SIZE, size);
    for (k = 0; k < cfg->nparts; k++) {
        const e_save_part *p = cfg->parts[k];
        uint32_t len = p->size(e);
        E_ASSERT(len <= SAVE_PART_MAX);
        save_put32(blob + at, p->tag);
        save_put32(blob + at + 4u, len);
        p->write(e, blob + at + SAVE_PART_HEAD);
        at += SAVE_PART_HEAD + save_pad4(len);
    }
    save_put32(blob + SAVE_AT_CRC, save_crc(blob, size));
    ok = e_platform_save_write(blob, size);
    e_arena_reset_to(arena, mark);
    return ok ? E_SAVE_OK : E_SAVE_FAILED;
}

/* Reads the blob and checks it; with apply, gives the parts their bytes. */
static int save_read(e_engine *e, const e_save_config *cfg, int apply)
{
    e_arena *arena = e_mem_frame();
    size_t mark = e_arena_mark(arena);
    uint32_t size = e_save_size(e, cfg), at, pass;
    uint8_t *blob = (uint8_t *)e_arena_alloc_aligned(arena, size, 4);
    int32_t got;
    int k, r = E_SAVE_OK;
    if (blob == NULL) return E_SAVE_NO_ROOM;
    got = e_platform_save_read(blob, size);
    if (got < 0) {
        r = E_SAVE_NONE;
    } else if ((uint32_t)got < E_SAVE_HEADER || save_get32(blob) != E_SAVE_MAGIC ||
               save_get16(blob + SAVE_AT_FORMAT) != E_SAVE_FORMAT ||
               save_get16(blob + SAVE_AT_NPARTS) != (uint16_t)cfg->nparts ||
               save_get32(blob + SAVE_AT_HASH) != cfg->data_hash) {
        r = E_SAVE_FOREIGN;
    } else if ((uint32_t)got != size || save_get32(blob + SAVE_AT_SIZE) != size ||
               save_get32(blob + SAVE_AT_CRC) != save_crc(blob, size)) {
        r = E_SAVE_CORRUPT;
    }
    /* Pass 0 checks every part; pass 1 (apply) takes them. */
    for (pass = 0; r == E_SAVE_OK && pass <= (uint32_t)(apply != 0); pass++) {
        at = E_SAVE_HEADER;
        for (k = 0; k < cfg->nparts && r == E_SAVE_OK; k++) {
            const e_save_part *p = cfg->parts[k];
            uint32_t len = p->size(e);
            if (save_get32(blob + at) != p->tag || save_get32(blob + at + 4u) != len ||
                !p->read(e, blob + at + SAVE_PART_HEAD, len, (int)pass)) {
                /* After the checks of pass 0 a part has no reason to refuse. */
                E_ASSERT(pass == 0);
                r = E_SAVE_CORRUPT;
            }
            at += SAVE_PART_HEAD + save_pad4(len);
        }
    }
    e_arena_reset_to(arena, mark);
    return r;
}

int e_save_check(e_engine *e, const e_save_config *cfg)
{
    return save_read(e, cfg, 0);
}

int e_save_load(e_engine *e, const e_save_config *cfg)
{
    return save_read(e, cfg, 1);
}
