/* e_memory.c — static heap, arenas and pools. See e_memory.h for the design. */
#include "e_memory.h"

#include <string.h>

E_STATIC_ASSERT((E_MEM_ALIGN & (E_MEM_ALIGN - 1)) == 0, e_mem_align_is_pow2);
E_STATIC_ASSERT(sizeof(void *) <= E_MEM_ALIGN, e_mem_align_holds_a_pointer);
E_STATIC_ASSERT(E_HEAP_SIZE > 0, e_mem_heap_not_empty);

/* The engine heap. The union gives it the alignment of uint64_t and of pointers; arenas
 * align every allocation on its actual address anyway, so a weaker base alignment would
 * only cost a few padding bytes, never a misaligned pointer. */
static union {
    uint8_t bytes[E_HEAP_SIZE];
    uint64_t align_u64;
    void *align_ptr;
} e_heap;

static struct {
    e_arena persistent;
    e_arena frame;
    e_pool *pools;          /* pools carved from the persistent arena */
    int sealed;
    uint32_t overflows;
    e_mem_overflow_fn hook; /* NULL: default hook */
} e_mem_state;

/* ---------------------------------------------------------------------------------------
 * Overflow reporting
 * ------------------------------------------------------------------------------------- */

static void e_mem_default_hook(e_mem_error error, const void *object, size_t requested,
                               size_t available)
{
    (void)object;
    (void)requested;
    (void)available;
#ifdef E_DEBUG
    if (error == E_MEM_POOL_EXHAUSTED)
        e_assert_fail("e_memory: pool exhausted (no free block left)", __FILE__, __LINE__);
    else
        e_assert_fail("e_memory: arena overflow (not enough room for the request)",
                      __FILE__, __LINE__);
#else
    (void)error;
#endif
}

static void e_mem_overflow(e_mem_error error, const void *object, size_t requested,
                           size_t available)
{
    e_mem_overflow_fn hook = e_mem_state.hook ? e_mem_state.hook : e_mem_default_hook;
    e_mem_state.overflows++;
    hook(error, object, requested, available);
}

e_mem_overflow_fn e_mem_set_overflow_hook(e_mem_overflow_fn hook)
{
    e_mem_overflow_fn previous = e_mem_state.hook ? e_mem_state.hook : e_mem_default_hook;
    e_mem_state.hook = hook;
    return previous;
}

/* ---------------------------------------------------------------------------------------
 * Arena
 * ------------------------------------------------------------------------------------- */

/* Bytes to add to p to reach the next multiple of align (a power of two). */
static size_t e_mem_pad(const uint8_t *p, size_t align)
{
    size_t misalign = (size_t)((uintptr_t)p & (uintptr_t)(align - 1));
    return misalign ? align - misalign : 0;
}

void e_arena_init(e_arena *arena, void *base, size_t size)
{
    E_ASSERT(base != NULL || size == 0);
    arena->base = (uint8_t *)base;
    arena->cap = base ? size : 0;
    arena->top = 0;
    arena->high = 0;
}

void *e_arena_alloc_aligned(e_arena *arena, size_t size, size_t align)
{
    size_t room, pad;
    uint8_t *p;

    if (align == 0)
        align = E_MEM_ALIGN;
    if ((align & (align - 1)) != 0) {
        E_ASSERT((align & (align - 1)) == 0); /* alignment must be a power of two */
        return NULL;
    }

    room = arena->cap - arena->top;
    if (arena->base == NULL) {
        e_mem_overflow(E_MEM_ARENA_OVERFLOW, arena, size, 0);
        return NULL;
    }

    /* Padding up to the next multiple of align, computed on the address itself. */
    pad = e_mem_pad(arena->base + arena->top, align);
    if (pad > room || size > room - pad) {
        e_mem_overflow(E_MEM_ARENA_OVERFLOW, arena, size, room);
        return NULL;
    }

    p = arena->base + arena->top + pad;
    arena->top += pad + size;
    if (arena->top > arena->high)
        arena->high = arena->top;
    return p;
}

void *e_arena_alloc(e_arena *arena, size_t size)
{
    return e_arena_alloc_aligned(arena, size, E_MEM_ALIGN);
}

void *e_arena_alloc_array(e_arena *arena, size_t elem_size, size_t count, size_t align)
{
    if (elem_size != 0 && count > SIZE_MAX / elem_size) {
        e_mem_overflow(E_MEM_ARENA_OVERFLOW, arena, SIZE_MAX, arena->cap - arena->top);
        return NULL;
    }
    return e_arena_alloc_aligned(arena, elem_size * count, align);
}

size_t e_arena_mark(const e_arena *arena)
{
    return arena->top;
}

void e_arena_reset_to(e_arena *arena, size_t mark)
{
    if (mark > arena->top) {
        E_ASSERT(mark <= arena->top); /* stale mark: taken before a reset */
        return;
    }
#ifdef E_DEBUG
    if (arena->top > mark)
        memset(arena->base + mark, E_MEM_POISON, arena->top - mark);
#endif
    arena->top = mark;
}

void e_arena_reset(e_arena *arena)
{
    e_arena_reset_to(arena, 0);
}

/* ---------------------------------------------------------------------------------------
 * Pool
 * ------------------------------------------------------------------------------------- */

static void e_pool_track(e_pool *pool)
{
    e_pool *p;
    for (p = e_mem_state.pools; p != NULL; p = p->next)
        if (p == pool)
            return; /* re-initialised: already in the list */
    pool->next = e_mem_state.pools;
    e_mem_state.pools = pool;
}

static void e_pool_untrack(e_pool *pool)
{
    e_pool **link;
    for (link = &e_mem_state.pools; *link != NULL; link = &(*link)->next) {
        if (*link == pool) {
            *link = pool->next;
            return;
        }
    }
}

int e_pool_init(e_pool *pool, e_arena *arena, size_t block_size, uint32_t count)
{
    size_t bs = block_size < sizeof(void *) ? sizeof(void *) : block_size;
    uint8_t *blocks;

    /* A pool struct re-initialised elsewhere must leave the persistent list. */
    e_pool_untrack(pool);
    memset(pool, 0, sizeof *pool);

    if (bs > SIZE_MAX - (E_MEM_ALIGN - 1)) {
        e_mem_overflow(E_MEM_ARENA_OVERFLOW, arena, SIZE_MAX, arena->cap - arena->top);
        return 0;
    }
    bs = (bs + (E_MEM_ALIGN - 1)) & ~(size_t)(E_MEM_ALIGN - 1);

    blocks = (uint8_t *)e_arena_alloc_array(arena, bs, count, E_MEM_ALIGN);
    if (blocks == NULL)
        return 0;

    pool->blocks = blocks;
    pool->block_size = bs;
    pool->count = count;
    if (arena == &e_mem_state.persistent)
        e_pool_track(pool);
    return 1;
}

void *e_pool_get(e_pool *pool)
{
    void *block;

    if (pool->free_list != NULL) {
        block = pool->free_list;
        memcpy(&pool->free_list, block, sizeof pool->free_list);
    } else if (pool->fresh < pool->count) {
        block = pool->blocks + (size_t)pool->fresh * pool->block_size;
        pool->fresh++;
    } else {
        e_mem_overflow(E_MEM_POOL_EXHAUSTED, pool, pool->block_size, 0);
        return NULL;
    }

    pool->used++;
    if (pool->used > pool->high)
        pool->high = pool->used;
    return block;
}

void e_pool_put(e_pool *pool, void *block)
{
    uintptr_t start, addr;

    if (block == NULL)
        return;

    start = (uintptr_t)pool->blocks;
    addr = (uintptr_t)block;
    /* Only blocks already handed out ([0, fresh)) can come back. */
    if (pool->used == 0 || addr < start ||
        addr >= start + (uintptr_t)pool->fresh * pool->block_size) {
        E_ASSERT(!"e_pool_put: pointer is not a block in use from this pool");
        return;
    }
#ifdef E_DEBUG
    if ((addr - start) % pool->block_size != 0) {
        E_ASSERT(!"e_pool_put: pointer is not the start of a block");
        return;
    }
#endif

    memcpy(block, &pool->free_list, sizeof pool->free_list);
    pool->free_list = block;
    pool->used--;
}

void e_pool_reset(e_pool *pool)
{
    pool->free_list = NULL;
    pool->fresh = 0;
    pool->used = 0;
}

/* ---------------------------------------------------------------------------------------
 * The engine heap
 * ------------------------------------------------------------------------------------- */

void e_mem_init(void)
{
    e_arena_init(&e_mem_state.persistent, e_heap.bytes, sizeof e_heap.bytes);
    e_arena_init(&e_mem_state.frame, NULL, 0);
    e_mem_state.pools = NULL;
    e_mem_state.sealed = 0;
    e_mem_state.overflows = 0;
}

void e_mem_seal(void)
{
    e_arena *pers = &e_mem_state.persistent;
    size_t top, pad, rest;

    if (e_mem_state.sealed || pers->base == NULL) {
        E_ASSERT(!"e_mem_seal: heap already sealed or not initialised");
        return;
    }

    top = pers->top;
    pad = e_mem_pad(pers->base + top, E_MEM_ALIGN);
    rest = pers->cap - top;

    /* The persistent arena keeps exactly what it used: later allocations overflow. */
    pers->cap = top;
    if (pad < rest)
        e_arena_init(&e_mem_state.frame, pers->base + top + pad, rest - pad);
    else
        e_arena_init(&e_mem_state.frame, NULL, 0);
    e_mem_state.sealed = 1;
}

int e_mem_is_sealed(void)
{
    return e_mem_state.sealed;
}

e_arena *e_mem_persistent(void)
{
    return &e_mem_state.persistent;
}

e_arena *e_mem_frame(void)
{
    return &e_mem_state.frame;
}

void e_mem_frame_reset(void)
{
    e_arena_reset(&e_mem_state.frame);
}

void e_mem_get_stats(e_mem_stats *stats)
{
    const e_pool *p;

    memset(stats, 0, sizeof *stats);
    stats->heap_size = sizeof e_heap.bytes;
    stats->persistent_used = e_mem_state.persistent.top;
    stats->persistent_cap = e_mem_state.persistent.cap;
    stats->frame_used = e_mem_state.frame.top;
    stats->frame_high = e_mem_state.frame.high;
    stats->frame_cap = e_mem_state.frame.cap;
    for (p = e_mem_state.pools; p != NULL; p = p->next) {
        stats->pool_count++;
        stats->pool_blocks += p->count;
        stats->pool_blocks_used += p->used;
        stats->pool_blocks_high += p->high;
        stats->pool_bytes += (size_t)p->count * p->block_size;
    }
    stats->overflows = e_mem_state.overflows;
}
