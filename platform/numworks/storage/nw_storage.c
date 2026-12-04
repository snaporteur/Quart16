/*
 * nw_storage.c - records of Epsilon's storage, from an external app on an
 * N0120 (nw_storage.h). Device build; the record logic also runs in the host
 * test test_nw_storage (NW_STORAGE_NO_DEVICE).
 *
 * NOT TESTED on a calculator: follow the checklist of docs/devices.md,
 * Python scripts backed up first.
 *
 * Everything here follows Epsilon's sources (github.com/numworks/epsilon,
 * master of 2026-10-12; the paths below are in that repository):
 *
 *   Userland header (shared/ion/src/device/shared/drivers/userland_header.h),
 *   at the start of the userland of the running slot:
 *     0x00 magic 0xDEC0EDFE (bytes FE ED C0 DE)   0x04 software version [8]
 *     0x0C storage address (RAM)                  0x10 storage size
 *     0x14 external apps flash start              0x18 external apps flash end
 *     0x1C..0x28 RAM range, device name sector    0x2C magic again
 *   The userland starts at slot + 64 KiB (kernel) + 64 KiB of extra data
 *   (EMBED_EXTRA_DATA=1, the official N0120 builds) or + 0, slot A at
 *   0x90000000 and B at 0x90400000 (include/n0120/config/board.h). The header
 *   taken is the one whose external apps range holds this code.
 *
 *   The storage address is that of FileSystem::sharedFileSystem, a
 *   GlobalBox<FileSystem> whose bytes are the object
 *   (shared/ion/include/ion/storage/file_system.h, 32-bit ARM layout):
 *     +0          m_magicHeader 0xEE0BDDBA
 *     +4          m_buffer[size]: | size (u16) | name.ext\0 | value | ... | 0 (u16) |
 *     +4+size     m_magicFooter 0xEE0BDDBA
 *     +8+size     m_delegate
 *     +12+size    m_recordNameVerifier: 3 StaticVectors (size_t + data):
 *                 8 pointers, 8 ints, 5 ReservedNamesArray of 16 B: 156 B
 *     +168+size   m_accessibleSize (== size outside exam mode)
 *     +172+size   m_lastRecordRetrieved (the CRC of a name, 0 for none)
 *     +176+size   m_lastRecordRetrievedPointer
 *
 * Rules taken from file_system.cpp:
 *   - the records end at a size of 0; what follows is NOT cleared (Epsilon
 *     moves records with memmove and leaves the old bytes), so a new record
 *     must write the size 0 after itself;
 *   - Epsilon keeps a cache of the last record found (its name's CRC and its
 *     address) and does not clear it when an external app returns
 *     (AppsContainer::switchToExternalApp), so records must not move under
 *     it: when ours must move others, the cache is cleared as
 *     notifyChangeToDelegate does, and only when the layout above checks out
 *     (m_accessibleSize equal to the size, the pointer null or in the buffer);
 *   - external apps cannot run in exam mode (home/controller.cpp), so no
 *     record is disabled at the end of the buffer while this code runs.
 * Writing: our record is rewritten in place when its size does not change,
 * resized in place when it is the last one, else removed (the records after
 * it move down) and written again at the end. Its size is written last.
 * Bytes are read one by one: no unaligned access.
 */
#include "../nw_storage.h"

#include <stddef.h>
#include <string.h>

#define NW_STORAGE_MAGIC 0xEE0BDDBAu
#define NW_USERLAND_MAGIC 0xDEC0EDFEu
/* Offsets in the userland header. */
#define NW_UH_STORAGE_ADDRESS 0x0Cu
#define NW_UH_STORAGE_SIZE 0x10u
#define NW_UH_APPS_START 0x14u
#define NW_UH_APPS_END 0x18u
#define NW_UH_FOOTER 0x2Cu
/* Offsets after the buffer (from the object's start, plus the size). */
#define NW_FS_ACCESSIBLE 168u
#define NW_FS_CACHE_CRC 172u
#define NW_FS_CACHE_POINTER 176u
#define NW_FS_TAIL 180u
/* Sizes that make sense for the buffer (42 KiB in Epsilon; a u16 record size). */
#define NW_STORAGE_MIN 64u
#define NW_STORAGE_MAX 0xFFFFu
/* The userland's RAM on an N0120 (board.h: SRAM minus the kernel's 4 KiB). */
#define NW_RAM_START 0x24000000u
#define NW_RAM_END 0x2403F000u

/* The storage: the records in [start, end), and Epsilon's cache when its
 * place was checked (else NULL). */
typedef struct nw_store {
    uint8_t *start;
    uint8_t *end;
    uint8_t *cache;
} nw_store;

static uint32_t nw_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void nw_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t nw_le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static void nw_put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

/* Takes the FileSystem object at `object` with a buffer of `size` bytes: 0
 * when its magics are not there. */
static int nw_bind(nw_store *s, uint8_t *object, uint32_t size)
{
    uint8_t *tail;
    uint32_t pointer, start;
    if (size < NW_STORAGE_MIN || size > NW_STORAGE_MAX) return 0;
    if (nw_le32(object) != NW_STORAGE_MAGIC || nw_le32(object + 4u + size) != NW_STORAGE_MAGIC) {
        return 0;
    }
    s->start = object + 4;
    s->end = object + 4 + size;
    /* The cache, where the layout says, if what is there looks like it. */
    tail = object + size;
    pointer = nw_le32(tail + NW_FS_CACHE_POINTER);
    start = (uint32_t)(uintptr_t)s->start;
    s->cache = NULL;
    if (nw_le32(tail + NW_FS_ACCESSIBLE) == size &&
        (pointer == 0 || (pointer >= start && pointer - start < size)) &&
        ((pointer == 0) == (nw_le32(tail + NW_FS_CACHE_CRC) == 0))) {
        s->cache = tail;
    }
    return 1;
}

/* Walks the records: *used gets where the size 0 that ends them is, *found
 * ours (or NULL). 0 when a record is not well formed or nothing ends them. */
static int nw_scan(const nw_store *s, const char *name, uint8_t **found, uint8_t **used)
{
    uint8_t *at = s->start;
    size_t namelen = strlen(name) + 1u;
    *found = NULL;
    for (;;) {
        uint32_t size;
        if (at + 2 > s->end) return 0;
        size = nw_le16(at);
        if (size == 0) break;
        if (size < 4u || size > (uint32_t)(s->end - at) || memchr(at + 2, 0, size - 2u) == NULL) {
            return 0;
        }
        if (*found == NULL && size >= 2u + namelen && memcmp(at + 2, name, namelen) == 0) {
            *found = at;
        }
        at += size;
    }
    *used = at;
    return 1;
}

static int32_t nw_store_read(const nw_store *s, const char *name, void *buf, uint32_t max)
{
    uint8_t *rec, *used;
    uint32_t namelen = (uint32_t)strlen(name) + 1u, len;
    if (!nw_scan(s, name, &rec, &used) || rec == NULL) return -1;
    len = nw_le16(rec) - 2u - namelen;
    if (len > max) len = max;
    memcpy(buf, rec + 2u + namelen, len);
    return (int32_t)len;
}

/* Writes record `name` at `at` (its size last), then the size 0 that ends the
 * records. */
static void nw_put_record(uint8_t *at, const char *name, uint32_t namelen, const void *bytes,
                          uint32_t len)
{
    uint32_t size = 2u + namelen + len;
    memmove(at + 2u + namelen, bytes, len);
    memcpy(at + 2, name, namelen);
    nw_put16(at + size, 0);
    nw_put16(at, size);
}

static int nw_store_write(nw_store *s, const char *name, const void *bytes, uint32_t len)
{
    uint8_t *rec, *used;
    uint32_t namelen = (uint32_t)strlen(name) + 1u;
    uint32_t size = 2u + namelen + len;
    if (namelen < 2u || size > 0xFFFFu) return 0;
    if (!nw_scan(s, name, &rec, &used)) return 0;
    if (rec != NULL && nw_le16(rec) == size) {
        memcpy(rec + 2u + namelen, bytes, len);   /* in place: nothing moves */
        return 1;
    }
    if (rec != NULL && rec + nw_le16(rec) == used) {
        /* The last record: resized where it is, nothing else moves. */
        if ((size_t)(s->end - rec) < (size_t)size + 2u) return 0;
        nw_put_record(rec, name, namelen, bytes, len);
        return 1;
    }
    if (rec != NULL) {
        /* Moving the records after ours needs Epsilon's cache cleared. */
        uint32_t old = nw_le16(rec);
        if (s->cache == NULL || (size_t)(s->end - used) + old < (size_t)size + 2u) return 0;
        memmove(rec, rec + old, (size_t)(used + 2 - (rec + old)));
        used -= old;
        nw_put32(s->cache + NW_FS_CACHE_CRC, 0);
        nw_put32(s->cache + NW_FS_CACHE_POINTER, 0);
    } else if ((size_t)(s->end - used) < (size_t)size + 2u) {
        return 0;
    }
    nw_put_record(used, name, namelen, bytes, len);
    return 1;
}

#ifndef NW_STORAGE_NO_DEVICE

/* Finds the storage through the userland header; 0 when anything is not as
 * expected. */
static int nw_find(nw_store *s)
{
    static const uint32_t slots[2] = { 0x90000000u, 0x90400000u };
    static const uint32_t offsets[2] = { 0x20000u, 0x10000u };
    uint32_t here = (uint32_t)(uintptr_t)&nw_find;
    int i, k;
    for (i = 0; i < 2; i++) {
        for (k = 0; k < 2; k++) {
            const uint8_t *h = (const uint8_t *)(uintptr_t)(slots[i] + offsets[k]);
            uint32_t address, size;
            if (nw_le32(h) != NW_USERLAND_MAGIC || nw_le32(h + NW_UH_FOOTER) != NW_USERLAND_MAGIC) {
                continue;
            }
            /* The header of the Epsilon that runs this app. */
            if (here < nw_le32(h + NW_UH_APPS_START) || here >= nw_le32(h + NW_UH_APPS_END)) {
                continue;
            }
            address = nw_le32(h + NW_UH_STORAGE_ADDRESS);
            size = nw_le32(h + NW_UH_STORAGE_SIZE);
            if ((address & 3u) != 0 || address < NW_RAM_START || size > NW_STORAGE_MAX ||
                address + size + NW_FS_TAIL > NW_RAM_END) {
                continue;
            }
            if (nw_bind(s, (uint8_t *)(uintptr_t)address, size)) return 1;
        }
    }
    return 0;
}

int32_t nw_storage_read(const char *name, void *buf, uint32_t max)
{
    nw_store s;
    return nw_find(&s) ? nw_store_read(&s, name, buf, max) : -1;
}

int nw_storage_write(const char *name, const void *bytes, uint32_t len)
{
    nw_store s;
    return nw_find(&s) ? nw_store_write(&s, name, bytes, len) : 0;
}

#endif /* NW_STORAGE_NO_DEVICE */
