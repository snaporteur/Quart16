/* e_memory.h — the engine heap: arenas, fixed-size pools and memory statistics.
 *
 * The engine never calls malloc. All of its memory comes from one static buffer of
 * E_HEAP_SIZE bytes (see e_config.h), handed out by bump allocators ("arenas") and by
 * fixed-size block allocators ("pools").
 *
 * Heap layout
 * -----------
 * The heap has two phases.
 *
 *   1. Init phase, right after e_mem_init(). The persistent arena owns the whole heap and
 *      the frame arena is empty (capacity 0). Every long-lived buffer is allocated here:
 *      band colour and depth buffers, engine and game state, and the pools carved with
 *      e_pool_init(pool, e_mem_persistent(), ...).
 *
 *   2. Run phase, after e_mem_seal(). The persistent arena is shrunk to exactly what it
 *      used, and the rest of the heap (aligned to E_MEM_ALIGN) becomes the frame arena:
 *
 *        e_heap: [ persistent allocations | pad | frame arena ........................ ]
 *                ^ start                        ^ frame base                  end ^
 *
 *      The frame arena holds per-frame scratch data (transformed vertices, triangle bins)
 *      and is emptied once per frame with e_mem_frame_reset(). A persistent allocation
 *      made after the seal overflows: it returns NULL and calls the overflow hook.
 *
 * Why this split: the frame arena automatically gets every byte the init phase did not
 * need, no size has to be guessed in advance for either side, and the two regions can never
 * overlap. The price is that all persistent allocations must happen before the seal, which
 * matches the engine (it allocates everything in e_init).
 *
 * Overflow
 * --------
 * No allocator ever writes outside its region. When a request cannot be served, the
 * allocator returns NULL and calls the overflow hook (e_mem_set_overflow_hook). The default
 * hook fails with a clear message through e_assert_fail in debug builds (E_DEBUG) and does
 * nothing in release builds, where the caller must handle NULL. Every overflow is also
 * counted in e_mem_stats.overflows.
 *
 * Arenas and pools can also be used on their own, on any caller-provided buffer.
 */
#ifndef E_MEMORY_H
#define E_MEMORY_H

#include "e_types.h"
#include "e_config.h"

/* Default alignment of every arena allocation and of every pool block, in bytes.
 * It covers every scalar type the engine uses (int64_t, pointers). */
#define E_MEM_ALIGN 8

/* ---------------------------------------------------------------------------------------
 * Overflow hook
 * ------------------------------------------------------------------------------------- */

typedef enum {
    E_MEM_ARENA_OVERFLOW = 1, /* an arena has not enough room left for the request */
    E_MEM_POOL_EXHAUSTED = 2  /* a pool has no free block left */
} e_mem_error;

/* Called on every overflow, before the allocator returns NULL.
 *   object    the e_arena or e_pool that failed;
 *   requested the requested size in bytes (arena) or the block size (pool);
 *   available the bytes left in the arena (alignment padding not deducted), or 0 for a pool.
 * The hook may return normally (the allocation then returns NULL) or not return at all. */
typedef void (*e_mem_overflow_fn)(e_mem_error error, const void *object,
                                  size_t requested, size_t available);

/* Installs a hook and returns the previous one. NULL restores the default hook. */
e_mem_overflow_fn e_mem_set_overflow_hook(e_mem_overflow_fn hook);

/* ---------------------------------------------------------------------------------------
 * Arena: bump allocator over a fixed region
 * ------------------------------------------------------------------------------------- */

typedef struct {
    uint8_t *base; /* start of the region */
    size_t cap;    /* size of the region in bytes */
    size_t top;    /* bytes in use, from base (includes alignment padding) */
    size_t high;   /* highest value top has ever reached */
} e_arena;

/* Makes the arena manage [base, base + size). base may be NULL only when size is 0. */
void e_arena_init(e_arena *arena, void *base, size_t size);

/* Returns size bytes aligned to E_MEM_ALIGN, or NULL on overflow. The memory is not cleared.
 * A zero-size request succeeds and returns an aligned pointer that must not be dereferenced. */
void *e_arena_alloc(e_arena *arena, size_t size);

/* Same, aligned to align bytes (a power of two; 0 means E_MEM_ALIGN). An alignment that is
 * not a power of two fails E_ASSERT in debug and returns NULL. */
void *e_arena_alloc_aligned(e_arena *arena, size_t size, size_t align);

/* Allocates count elements of elem_size bytes each. The multiplication is checked: a product
 * that does not fit in size_t is an overflow, never a wrapped small allocation. */
void *e_arena_alloc_array(e_arena *arena, size_t elem_size, size_t count, size_t align);

/* Typed allocation of count objects of the given type, aligned to E_MEM_ALIGN (not cleared). */
#define E_ARENA_NEW(arena, type, count) \
    ((type *)e_arena_alloc_array((arena), sizeof(type), (size_t)(count), E_MEM_ALIGN))

/* Returns the current position, to be restored later with e_arena_reset_to. */
size_t e_arena_mark(const e_arena *arena);

/* Frees everything allocated since mark. A mark above the current position (stale mark)
 * fails E_ASSERT in debug and is ignored. In debug builds the freed bytes are filled with
 * E_MEM_POISON to expose use-after-reset bugs. */
void e_arena_reset_to(e_arena *arena, size_t mark);

/* Frees everything. The high-water mark is kept. */
void e_arena_reset(e_arena *arena);

/* Byte filled into freed arena memory in debug builds. */
#define E_MEM_POISON 0xCD

static E_INLINE size_t e_arena_used(const e_arena *arena) { return arena->top; }
static E_INLINE size_t e_arena_high_water(const e_arena *arena) { return arena->high; }
static E_INLINE size_t e_arena_capacity(const e_arena *arena) { return arena->cap; }
static E_INLINE size_t e_arena_remaining(const e_arena *arena)
{
    return arena->cap - arena->top;
}

/* ---------------------------------------------------------------------------------------
 * Pool: fixed-size blocks with an intrusive free list, O(1) get and put
 * ------------------------------------------------------------------------------------- */

typedef struct e_pool {
    uint8_t *blocks;       /* first block */
    void *free_list;       /* returned blocks; the link is stored inside each free block */
    size_t block_size;     /* requested size rounded up to E_MEM_ALIGN (and >= a pointer) */
    uint32_t count;        /* number of blocks */
    uint32_t fresh;        /* blocks [fresh, count) have never been handed out */
    uint32_t used;         /* blocks currently handed out */
    uint32_t high;         /* highest value used has ever reached */
    struct e_pool *next;   /* link in the list of persistent pools (statistics) */
} e_pool;

/* Carves count blocks of block_size bytes out of the arena. Initialisation is O(1): blocks
 * are threaded into the free list lazily. Returns 1 on success. On failure (arena overflow,
 * or block_size * count too large) it returns 0 and leaves an empty pool whose e_pool_get
 * always fails.
 * A pool carved from e_mem_persistent() is included in the e_mem_get_stats pool totals until
 * the next e_mem_init, so its e_pool struct must stay alive (static or in persistent memory). */
int e_pool_init(e_pool *pool, e_arena *arena, size_t block_size, uint32_t count);

/* Returns a free block aligned to E_MEM_ALIGN (not cleared), or NULL when the pool is
 * exhausted (the overflow hook is called). */
void *e_pool_get(e_pool *pool);

/* Gives a block back. NULL is ignored. In debug builds, a pointer that is not a block of
 * this pool fails E_ASSERT and is ignored. Putting the same block twice is not detected. */
void e_pool_put(e_pool *pool, void *block);

/* Makes every block free again. The high-water mark is kept. */
void e_pool_reset(e_pool *pool);

static E_INLINE uint32_t e_pool_used(const e_pool *pool) { return pool->used; }
static E_INLINE uint32_t e_pool_high_water(const e_pool *pool) { return pool->high; }
static E_INLINE uint32_t e_pool_capacity(const e_pool *pool) { return pool->count; }
static E_INLINE size_t e_pool_block_size(const e_pool *pool) { return pool->block_size; }

/* ---------------------------------------------------------------------------------------
 * The engine heap
 * ------------------------------------------------------------------------------------- */

/* (Re)starts the heap in the init phase: the persistent arena owns all of it, the frame
 * arena is empty, the pool list, the high-water marks and the overflow count are cleared.
 * The overflow hook is kept. Every pointer handed out before is invalid afterwards. */
void e_mem_init(void);

/* Ends the init phase: the unused part of the heap becomes the frame arena. Sealing twice
 * fails E_ASSERT in debug and is ignored. */
void e_mem_seal(void);

/* Non-zero once e_mem_seal has been called since the last e_mem_init. */
int e_mem_is_sealed(void);

/* The two arenas of the engine heap. */
e_arena *e_mem_persistent(void);
e_arena *e_mem_frame(void);

/* Empties the frame arena. Call it once per frame, before any per-frame allocation. */
void e_mem_frame_reset(void);

typedef struct {
    size_t heap_size;          /* bytes in the static heap */
    size_t persistent_used;    /* bytes used by persistent allocations */
    size_t persistent_cap;     /* whole heap before the seal, persistent_used after it */
    size_t frame_used;         /* bytes used in the frame arena right now */
    size_t frame_high;         /* most bytes the frame arena has held since e_mem_init */
    size_t frame_cap;          /* frame arena size, 0 before the seal */
    uint32_t pool_count;       /* pools carved from the persistent arena */
    uint32_t pool_blocks;      /* their blocks, all pools together */
    uint32_t pool_blocks_used; /* blocks handed out right now */
    uint32_t pool_blocks_high; /* sum of each pool's high-water mark */
    size_t pool_bytes;         /* bytes held by their blocks */
    uint32_t overflows;        /* overflow events since e_mem_init, any arena or pool */
} e_mem_stats;

void e_mem_get_stats(e_mem_stats *stats);

#endif /* E_MEMORY_H */
