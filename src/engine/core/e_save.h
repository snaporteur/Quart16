/*
 * e_save.h - saving and loading a game: one versioned blob that the platform
 * stores (docs/logic.md, "Saving").
 *
 * The blob is made of PARTS, each the state of one module: the engine gives
 * the logic's (e_logic_save_part: gamestates, variables, flags, results and the
 * entities' state) and the panels' (e_ui_save_part: the overlays shown), the
 * game adds its own (the player: scene, place, health, weapons). Nothing here
 * knows what a part holds.
 *
 *   header   magic E_SAVE_MAGIC, E_SAVE_FORMAT, the number of parts, the hash
 *            of the game data (DATA_HASH of data.h: a save of other data is
 *            refused), the size of the whole blob, a CRC-32 of everything but
 *            the CRC itself.
 *   parts    for each: its tag, its length, its bytes, padded to 4 bytes.
 *
 * The blob is built in the frame arena and given to the platform hook
 * e_platform_save_write; e_platform_save_read gives it back (e_engine.h). The
 * engine does no I/O. Parts are written in the native byte order: a save is
 * read by a build of the same platform.
 *
 * Every part has a fixed size for a given game data (the logic writes its
 * whole queue), so the blob has one size, which also bounds what is read.
 *
 * Call these from the game's update, outside of e_logic_update (the logic's
 * part replaces the message queue): the demo asks with the player's inputs
 * Save and Load and does it after the logic (g_save.c).
 */
#ifndef E_SAVE_H
#define E_SAVE_H

#include "e_types.h"

struct e_engine;

/* "TSAV" in the first 4 bytes, read as a little-endian word. */
#define E_SAVE_MAGIC  0x56415354u
/* Bump when the header or a part of the engine changes. */
#define E_SAVE_FORMAT 1u
/* Bytes of the header. */
#define E_SAVE_HEADER 20u

/* A tag of four characters, e.g. E_SAVE_TAG('L', 'O', 'G', 'C'). */
#define E_SAVE_TAG(a, b, c, d)                                                \
    ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) |                \
     ((uint32_t)(uint8_t)(c) << 16) | ((uint32_t)(uint8_t)(d) << 24))

/* One part of the blob. */
typedef struct e_save_part {
    uint32_t tag;
    /* Its bytes, always the same number for one game data (at most 65 535). */
    uint32_t (*size)(struct e_engine *e);
    /* Writes size() bytes at `out` (4-byte aligned). */
    void (*write)(struct e_engine *e, uint8_t *out);
    /* Reads `len` bytes at `in` (4-byte aligned). With apply = 0 it only checks
     * them and changes nothing; with apply = 1 it takes them (only after every
     * part said yes). Returns 1 when they are valid. */
    int (*read)(struct e_engine *e, const uint8_t *in, uint32_t len, int apply);
} e_save_part;

/* What a game saves: its parts, in the order they are read back (the logic
 * first: what the game's part does may depend on it), and DATA_HASH. */
typedef struct e_save_config {
    const e_save_part *const *parts;
    int      nparts;
    uint32_t data_hash;
} e_save_config;

/* Results. */
enum {
    E_SAVE_OK = 0,
    E_SAVE_NONE = -1,     /* nothing stored (or the platform cannot store) */
    E_SAVE_FOREIGN = -2,  /* not a save, another format, or of other game data */
    E_SAVE_CORRUPT = -3,  /* wrong size, CRC, part, or a part refused it */
    E_SAVE_NO_ROOM = -4,  /* the frame arena cannot hold the blob */
    E_SAVE_FAILED = -5    /* the platform could not store it */
};

/* Bytes of the blob of this game data. */
uint32_t e_save_size(struct e_engine *e, const e_save_config *cfg);

/* Builds the blob in the frame arena and gives it to e_platform_save_write.
 * E_SAVE_OK, E_SAVE_NO_ROOM or E_SAVE_FAILED. The arena is left as it was. */
int e_save_write(struct e_engine *e, const e_save_config *cfg);

/* Reads the stored blob and checks it all, parts included (apply = 0), without
 * changing anything: E_SAVE_OK when e_save_load would succeed. */
int e_save_check(struct e_engine *e, const e_save_config *cfg);

/* Reads, checks, then gives each part its bytes (apply = 1), in order. Nothing
 * changes unless it returns E_SAVE_OK. */
int e_save_load(struct e_engine *e, const e_save_config *cfg);

/* CRC-32 (IEEE, reflected, as zlib's), bit by bit (no table): the checksum of
 * the blob is that of its bytes without the CRC field. */
uint32_t e_save_crc32(const uint8_t *p, uint32_t n);

#endif /* E_SAVE_H */
