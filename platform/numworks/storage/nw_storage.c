/*
 * nw_storage.c - records of Epsilon's storage, from an external app on an
 * N0120 (nw_storage.h). Device build only.
 *
 * NOT TESTED on a calculator (nothing here can run on the computer): follow
 * the checklist of docs/devices.md, Python scripts backed up first.
 *
 * The format and the way to the storage come from NumWorks Extapp Storage
 * (https://framagit.org/Yaya.Cout/numworks-extapp-storage, storage.c), used
 * under its MIT licence:
 *
 *   Copyright (c) 2025 Yann COUTURIER
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a
 *   copy of this software and associated documentation files (the
 *   "Software"), to deal in the Software without restriction, including
 *   without limitation the rights to use, copy, modify, merge, publish,
 *   distribute, sublicense, and/or sell copies of the Software, and to permit
 *   persons to whom the Software is furnished to do so, subject to the
 *   following conditions:
 *
 *   The above copyright notice and this permission notice shall be included
 *   in all copies or substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 *   OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 *   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN
 *   NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 *   DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 *   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
 *   USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * This file is a rewrite, more defensive than the original:
 *   - The userland header is the one whose magic is FE ED C0 DE (bytes in
 *     that order): tried where the library computes it from the word at
 *     0x24000004, then at the starts of the two slots, 0x90020000 and
 *     0x90420000. Storage address at offset 0xC, size at 0x10.
 *   - The storage must lie in the N0120's RAM, start with the magic
 *     BA DD 0B EE and end with it too: the footer is looked for at
 *     address + size - 4 and at address + 4 + size, and records never go
 *     past it.
 *   - Records: a 16-bit size (the whole record), a name ending with 0, the
 *     content. A size of 0 ends them; the rest up to the footer is zero.
 *     Every record is checked before anything is written: a size that runs
 *     past the end, a name without its 0, or a free space that is not zero
 *     makes the write refused.
 *   - Our record is rewritten in place when its size does not change (the
 *     other records do not move: "pr.sys" and "gp.sys" stay first); else it
 *     is removed (the records after it move down, as Epsilon does) and
 *     written again at the end, its size last, so that a record cut short
 *     by a power loss is not one.
 * Bytes are read one by one: no unaligned access, any byte order.
 */
#include "nw_storage.h"

#include <stddef.h>
#include <string.h>

/* N0120 RAM, where the stack and the storage are. */
#define NW_RAM_START 0x24000000u
#define NW_RAM_END   0x24080000u

#define NW_USERLAND_MAGIC_OFFSET 0x0u
#define NW_STORAGE_ADDRESS_OFFSET 0xCu
#define NW_STORAGE_SIZE_OFFSET 0x10u

/* Sizes that make sense for Epsilon's storage. */
#define NW_STORAGE_MIN 64u
#define NW_STORAGE_MAX 0x20000u

static const uint8_t nw_userland_magic[4] = { 0xFE, 0xED, 0xC0, 0xDE };
static const uint8_t nw_storage_magic[4] = { 0xBA, 0xDD, 0x0B, 0xEE };

/* The records: [start, end) between the magics. */
typedef struct nw_store {
    uint8_t *start;
    uint8_t *end;
} nw_store;

static uint32_t nw_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t nw_le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static int nw_in_ram(uint32_t address, uint32_t size)
{
    return address >= NW_RAM_START && address < NW_RAM_END && size <= NW_RAM_END - address;
}

/* The userland header the library finds: from the word at 0x24000004, on an
 * N0120 only (the stack in its RAM). */
static uint32_t nw_library_header(void)
{
    uint32_t here = 0;
    uint32_t sp = (uint32_t)(uintptr_t)&here;
    uint32_t base;
    if (sp < NW_RAM_START || sp >= 0x24050000u) return 0;
    base = nw_le32((const uint8_t *)(uintptr_t)0x24000004u);
    return base + 0x20000u - 0x8u;
}

/* Finds the storage; 0 when anything is not as expected. */
static int nw_find(nw_store *s)
{
    const uint32_t candidates[3] = { nw_library_header(), 0x90020000u, 0x90420000u };
    int k;
    for (k = 0; k < 3; k++) {
        const uint8_t *h;
        uint32_t address, size;
        uint8_t *base;
        uint32_t c = candidates[k];
        /* The library's candidate must be in RAM or in the external flash. */
        if (c == 0 || !((c >= 0x90000000u && c < 0x90800000u) || nw_in_ram(c, 0x20u))) {
            continue;
        }
        h = (const uint8_t *)(uintptr_t)c;
        if (memcmp(h + NW_USERLAND_MAGIC_OFFSET, nw_userland_magic, 4) != 0) continue;
        address = nw_le32(h + NW_STORAGE_ADDRESS_OFFSET);
        size = nw_le32(h + NW_STORAGE_SIZE_OFFSET);
        if ((address & 3u) != 0 || size < NW_STORAGE_MIN || size > NW_STORAGE_MAX ||
            !nw_in_ram(address, size + 8u)) {
            continue;
        }
        base = (uint8_t *)(uintptr_t)address;
        if (memcmp(base, nw_storage_magic, 4) != 0) continue;
        s->start = base + 4;
        /* The footer: size may or may not count the two magics. */
        if (memcmp(base + size - 4u, nw_storage_magic, 4) == 0) {
            s->end = base + size - 4u;
        } else if (memcmp(base + 4u + size, nw_storage_magic, 4) == 0) {
            s->end = base + 4u + size;
        } else {
            continue;
        }
        return 1;
    }
    return 0;
}

/* Walks the records: *used gets the end of the last one, *found ours (or
 * NULL). 0 when a record is not well formed, or the free space is not zero. */
static int nw_scan(const nw_store *s, const char *name, uint8_t **found, uint8_t **used)
{
    uint8_t *at = s->start;
    size_t namelen = strlen(name) + 1u;
    *found = NULL;
    while (at + 2 <= s->end) {
        uint32_t size = nw_le16(at);
        uint8_t *next;
        if (size == 0) break;
        next = at + size;
        if (size < 4u || next > s->end || memchr(at + 2, 0, size - 2u) == NULL) return 0;
        if (*found == NULL && size >= 2u + namelen && memcmp(at + 2, name, namelen) == 0) {
            *found = at;
        }
        at = next;
    }
    if (at > s->end) return 0;
    *used = at;
    for (; at < s->end; at++) {
        if (*at != 0) return 0;
    }
    return 1;
}

int32_t nw_storage_read(const char *name, void *buf, uint32_t max)
{
    nw_store s;
    uint8_t *rec, *used;
    uint32_t namelen = (uint32_t)strlen(name) + 1u, len;
    if (!nw_find(&s) || !nw_scan(&s, name, &rec, &used) || rec == NULL) return -1;
    len = nw_le16(rec) - 2u - namelen;
    if (len > max) len = max;
    memcpy(buf, rec + 2u + namelen, len);
    return (int32_t)len;
}

int nw_storage_write(const char *name, const void *bytes, uint32_t len)
{
    nw_store s;
    uint8_t *rec, *used;
    uint32_t namelen = (uint32_t)strlen(name) + 1u;
    uint32_t size = 2u + namelen + len;
    if (namelen < 2u || size > 0xFFFFu) return 0;
    if (!nw_find(&s) || !nw_scan(&s, name, &rec, &used)) return 0;
    if (rec != NULL && nw_le16(rec) == size) {
        memcpy(rec + 2u + namelen, bytes, len);   /* in place: nothing moves */
        return 1;
    }
    /* Room at the end, once ours is gone. */
    if ((size_t)(s.end - used) + (rec != NULL ? nw_le16(rec) : 0u) < (size_t)size) return 0;
    if (rec != NULL) {
        uint32_t old = nw_le16(rec);
        memmove(rec, rec + old, (size_t)(used - (rec + old)));
        used -= old;
        memset(used, 0, old);
    }
    memcpy(used + 2, name, namelen);
    memcpy(used + 2 + namelen, bytes, len);
    used[0] = (uint8_t)(size & 0xFFu);   /* last: the record exists from here */
    used[1] = (uint8_t)(size >> 8);
    return 1;
}
