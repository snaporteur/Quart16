/* test_memory.c — unit tests for e_memory (arenas, pools, engine heap).
 * Standalone program: returns non-zero when a check fails.
 * Overflows are observed through e_mem_set_overflow_hook, so the default hook (which fails
 * E_ASSERT in debug builds) is never reached. Checks that rely on an E_ASSERT failing
 * (bad alignment, stale mark, foreign pool pointer) only run in release builds. */
#include "e_memory.h"

#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failures++;                                                        \
            printf("%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

#define IS_ALIGNED(p, n) ((((uintptr_t)(p)) & ((uintptr_t)(n) - 1)) == 0)

/* ---- overflow hook that records the last event ---------------------------------------- */

static struct {
    int calls;
    e_mem_error error;
    const void *object;
    size_t requested;
    size_t available;
} g_hook;

static void record_hook(e_mem_error error, const void *object, size_t requested,
                        size_t available)
{
    g_hook.calls++;
    g_hook.error = error;
    g_hook.object = object;
    g_hook.requested = requested;
    g_hook.available = available;
}

static void hook_clear(void)
{
    memset(&g_hook, 0, sizeof g_hook);
}

/* A test buffer aligned at least like uint64_t. */
static union {
    uint8_t bytes[1024];
    uint64_t align;
} g_buf;

/* ---- arenas ---------------------------------------------------------------------------- */

static void test_arena_alignment(void)
{
    e_arena a;
    uint8_t *p;
    size_t align;

    e_arena_init(&a, g_buf.bytes, sizeof g_buf.bytes);
    CHECK_EQ(e_arena_capacity(&a), sizeof g_buf.bytes);
    CHECK_EQ(e_arena_used(&a), 0u);

    p = (uint8_t *)e_arena_alloc(&a, 1);
    CHECK(p != NULL && IS_ALIGNED(p, E_MEM_ALIGN));
    p = (uint8_t *)e_arena_alloc(&a, 3);
    CHECK(p != NULL && IS_ALIGNED(p, E_MEM_ALIGN));
    CHECK_EQ(e_arena_used(&a), 8u + 3u);

    for (align = 1; align <= 256; align <<= 1) {
        p = (uint8_t *)e_arena_alloc_aligned(&a, 5, align);
        CHECK(p != NULL && IS_ALIGNED(p, align));
    }

    /* align 0 means the default alignment. */
    e_arena_alloc(&a, 1);
    p = (uint8_t *)e_arena_alloc_aligned(&a, 4, 0);
    CHECK(p != NULL && IS_ALIGNED(p, E_MEM_ALIGN));

    /* A misaligned base still gives aligned pointers. */
    e_arena_init(&a, g_buf.bytes + 3, 64);
    p = (uint8_t *)e_arena_alloc(&a, 8);
    CHECK(p == g_buf.bytes + 8);
    CHECK_EQ(e_arena_used(&a), 5u + 8u);

    /* Typed allocation. */
    {
        int64_t *v;
        e_arena_init(&a, g_buf.bytes, sizeof g_buf.bytes);
        e_arena_alloc(&a, 1);
        v = E_ARENA_NEW(&a, int64_t, 10);
        CHECK(v != NULL && IS_ALIGNED(v, E_MEM_ALIGN));
        CHECK_EQ(e_arena_used(&a), 8u + 10u * sizeof(int64_t));
        v[9] = 42;
        CHECK_EQ(v[9], 42);
    }

    /* Zero-size allocation succeeds and consumes nothing but padding. */
    e_arena_init(&a, g_buf.bytes, sizeof g_buf.bytes);
    CHECK(e_arena_alloc(&a, 0) != NULL);
    CHECK_EQ(e_arena_used(&a), 0u);

#ifndef E_DEBUG
    /* Non power-of-two alignment: NULL, no allocation, not an overflow. */
    hook_clear();
    CHECK(e_arena_alloc_aligned(&a, 4, 3) == NULL);
    CHECK(e_arena_alloc_aligned(&a, 4, 12) == NULL);
    CHECK_EQ(e_arena_used(&a), 0u);
    CHECK_EQ(g_hook.calls, 0);
#endif
}

static void test_arena_mark_reset(void)
{
    e_arena a;
    uint8_t *p1, *p2, *p3;
    size_t mark;

    e_arena_init(&a, g_buf.bytes, sizeof g_buf.bytes);
    p1 = (uint8_t *)e_arena_alloc(&a, 16);
    mark = e_arena_mark(&a);
    CHECK_EQ(mark, 16u);

    p2 = (uint8_t *)e_arena_alloc(&a, 100);
    CHECK(p2 == p1 + 16);
    memset(p2, 0x11, 100);
    CHECK_EQ(e_arena_used(&a), 116u);
    CHECK_EQ(e_arena_high_water(&a), 116u);

    e_arena_reset_to(&a, mark);
    CHECK_EQ(e_arena_used(&a), 16u);
    CHECK_EQ(e_arena_high_water(&a), 116u);
#ifdef E_DEBUG
    CHECK_EQ(p2[0], E_MEM_POISON);
    CHECK_EQ(p2[99], E_MEM_POISON);
#endif

    /* The freed space is reused. */
    p3 = (uint8_t *)e_arena_alloc(&a, 40);
    CHECK(p3 == p2);
    CHECK_EQ(e_arena_high_water(&a), 116u);

    /* Nested marks. */
    {
        size_t m1 = e_arena_mark(&a), m2;
        e_arena_alloc(&a, 8);
        m2 = e_arena_mark(&a);
        e_arena_alloc(&a, 8);
        e_arena_reset_to(&a, m2);
        CHECK_EQ(e_arena_used(&a), m2);
        e_arena_reset_to(&a, m1);
        CHECK_EQ(e_arena_used(&a), m1);
    }

    e_arena_reset(&a);
    CHECK_EQ(e_arena_used(&a), 0u);
    CHECK_EQ(e_arena_remaining(&a), sizeof g_buf.bytes);
    CHECK_EQ(e_arena_high_water(&a), 116u);
    CHECK(e_arena_alloc(&a, 1) == p1);

#ifndef E_DEBUG
    /* A stale mark (above the current position) is ignored. */
    e_arena_reset(&a);
    e_arena_reset_to(&a, 500);
    CHECK_EQ(e_arena_used(&a), 0u);
#endif
}

static void test_arena_overflow(void)
{
    e_arena a;
    void *p;

    e_arena_init(&a, g_buf.bytes, 64);

    hook_clear();
    p = e_arena_alloc(&a, 64);
    CHECK(p != NULL);
    CHECK_EQ(g_hook.calls, 0);

    p = e_arena_alloc(&a, 1);
    CHECK(p == NULL);
    CHECK_EQ(g_hook.calls, 1);
    CHECK_EQ(g_hook.error, E_MEM_ARENA_OVERFLOW);
    CHECK(g_hook.object == &a);
    CHECK_EQ(g_hook.requested, 1u);
    CHECK_EQ(g_hook.available, 0u);
    CHECK_EQ(e_arena_used(&a), 64u);

    /* Overflow caused by the alignment padding alone. */
    e_arena_reset(&a);
    hook_clear();
    CHECK(e_arena_alloc(&a, 1) != NULL);
    CHECK(e_arena_alloc(&a, 57) == NULL); /* 7 bytes of padding + 57 > 63 */
    CHECK_EQ(g_hook.calls, 1);
    CHECK_EQ(g_hook.available, 63u);
    CHECK(e_arena_alloc(&a, 56) != NULL); /* exactly fits */
    CHECK_EQ(e_arena_used(&a), 64u);
    CHECK_EQ(e_arena_remaining(&a), 0u);

    /* Huge requests and huge alignments never wrap around. */
    e_arena_reset(&a);
    hook_clear();
    CHECK(e_arena_alloc(&a, SIZE_MAX) == NULL);
    CHECK(e_arena_alloc(&a, SIZE_MAX - 3) == NULL);
    CHECK(e_arena_alloc_aligned(&a, 1, (size_t)1 << 30) == NULL ||
          IS_ALIGNED(g_buf.bytes, (size_t)1 << 30));
    CHECK(e_arena_alloc_array(&a, SIZE_MAX / 2 + 1, 2, 8) == NULL);
    CHECK_EQ(g_hook.requested, SIZE_MAX);
    CHECK(E_ARENA_NEW(&a, uint32_t, SIZE_MAX / 2) == NULL);
    CHECK(g_hook.calls >= 4);
    CHECK_EQ(e_arena_used(&a), 0u);

    /* An arena with no memory always overflows, even for zero bytes. */
    {
        e_arena empty;
        e_arena_init(&empty, NULL, 0);
        hook_clear();
        CHECK(e_arena_alloc(&empty, 0) == NULL);
        CHECK(e_arena_alloc(&empty, 4) == NULL);
        CHECK_EQ(g_hook.calls, 2);
    }
}

/* Fills every allocation of an arena and a pool until both overflow, and checks that not one
 * byte around their region changed (a stand-in for AddressSanitizer on static buffers). */
static void test_no_write_outside(void)
{
    e_arena a;
    e_pool pool;
    uint8_t *p;
    size_t i, sizes[5] = {1, 7, 8, 13, 3};
    int n = 0;

    memset(g_buf.bytes, 0xEE, 256);
    e_arena_init(&a, g_buf.bytes + 16, 128);
    hook_clear();
    while ((p = (uint8_t *)e_arena_alloc(&a, sizes[n % 5])) != NULL) {
        memset(p, 0x11, sizes[n % 5]);
        n++;
    }
    CHECK(n > 5);
    CHECK_EQ(g_hook.calls, 1);

    /* A pool in the last free bytes of the arena: 3 blocks of 8 bytes at most. */
    e_arena_init(&a, g_buf.bytes + 16, 128);
    e_arena_alloc(&a, 100);
    CHECK(e_pool_init(&pool, &a, 8, 3) == 1);
    while ((p = (uint8_t *)e_pool_get(&pool)) != NULL)
        memset(p, 0x22, e_pool_block_size(&pool));
    CHECK_EQ(e_pool_used(&pool), 3u);

    for (i = 0; i < 16; i++)
        CHECK_EQ(g_buf.bytes[i], 0xEE);
    for (i = 16 + 128; i < 256; i++)
        CHECK_EQ(g_buf.bytes[i], 0xEE);
}

/* ---- pools ----------------------------------------------------------------------------- */

static void test_pool(void)
{
    e_arena a;
    e_pool pool;
    void *blk[4];
    void *p;
    int i, j;

    e_arena_init(&a, g_buf.bytes, sizeof g_buf.bytes);
    CHECK(e_pool_init(&pool, &a, 12, 4) == 1);
    CHECK_EQ(e_pool_block_size(&pool), 16u);
    CHECK_EQ(e_pool_capacity(&pool), 4u);
    CHECK_EQ(e_pool_used(&pool), 0u);
    CHECK_EQ(e_arena_used(&a), 64u);

    for (i = 0; i < 4; i++) {
        blk[i] = e_pool_get(&pool);
        CHECK(blk[i] != NULL && IS_ALIGNED(blk[i], E_MEM_ALIGN));
        memset(blk[i], 0xA0 + i, 16);
        for (j = 0; j < i; j++)
            CHECK(blk[i] != blk[j]);
    }
    CHECK_EQ(e_pool_used(&pool), 4u);
    CHECK_EQ(e_pool_high_water(&pool), 4u);

    /* Exhaustion: NULL and the hook. */
    hook_clear();
    CHECK(e_pool_get(&pool) == NULL);
    CHECK_EQ(g_hook.calls, 1);
    CHECK_EQ(g_hook.error, E_MEM_POOL_EXHAUSTED);
    CHECK(g_hook.object == &pool);
    CHECK_EQ(g_hook.requested, 16u);
    CHECK_EQ(e_pool_used(&pool), 4u);

    /* Reuse, last in first out; the other blocks are untouched. */
    e_pool_put(&pool, blk[1]);
    e_pool_put(&pool, blk[3]);
    CHECK_EQ(e_pool_used(&pool), 2u);
    CHECK(e_pool_get(&pool) == blk[3]);
    CHECK(e_pool_get(&pool) == blk[1]);
    CHECK(e_pool_get(&pool) == NULL);
    CHECK_EQ(((uint8_t *)blk[0])[15], 0xA0);
    CHECK_EQ(((uint8_t *)blk[2])[0], 0xA2);
    CHECK_EQ(e_pool_high_water(&pool), 4u);

    /* NULL is ignored. */
    e_pool_put(&pool, NULL);
    CHECK_EQ(e_pool_used(&pool), 4u);

    /* Reset frees everything and keeps the high-water mark. */
    for (i = 0; i < 4; i++)
        e_pool_put(&pool, blk[i]);
    CHECK_EQ(e_pool_used(&pool), 0u);
    e_pool_reset(&pool);
    CHECK_EQ(e_pool_used(&pool), 0u);
    CHECK_EQ(e_pool_high_water(&pool), 4u);
    p = e_pool_get(&pool);
    CHECK(p == blk[0]);
    CHECK_EQ(e_pool_high_water(&pool), 4u);

    /* Interleaved get/put never hands the same block out twice. */
    e_pool_reset(&pool);
    {
        void *x = e_pool_get(&pool), *y = e_pool_get(&pool), *z;
        e_pool_put(&pool, x);
        z = e_pool_get(&pool);
        CHECK(z == x && z != y);
        CHECK(e_pool_get(&pool) != y);
        CHECK_EQ(e_pool_used(&pool), 3u);
    }

    /* Tiny blocks are rounded up to hold the free-list link. */
    CHECK(e_pool_init(&pool, &a, 1, 3) == 1);
    CHECK_EQ(e_pool_block_size(&pool), (size_t)E_MEM_ALIGN);

#ifndef E_DEBUG
    /* Foreign pointers and double puts on an empty pool are ignored. */
    e_pool_reset(&pool);
    p = e_pool_get(&pool);
    e_pool_put(&pool, g_buf.bytes); /* outside the pool */
    CHECK_EQ(e_pool_used(&pool), 1u);
    e_pool_put(&pool, p);
    e_pool_put(&pool, p);
    CHECK_EQ(e_pool_used(&pool), 0u);
#endif
}

static void test_pool_init_failure(void)
{
    e_arena a;
    e_pool pool;

    e_arena_init(&a, g_buf.bytes, 100);
    hook_clear();
    CHECK(e_pool_init(&pool, &a, 16, 10) == 0); /* 160 > 100 bytes */
    CHECK_EQ(g_hook.calls, 1);
    CHECK_EQ(g_hook.error, E_MEM_ARENA_OVERFLOW);
    CHECK_EQ(e_arena_used(&a), 0u);
    CHECK_EQ(e_pool_capacity(&pool), 0u);

    CHECK(e_pool_get(&pool) == NULL);
    CHECK_EQ(g_hook.calls, 2);
    CHECK_EQ(g_hook.error, E_MEM_POOL_EXHAUSTED);

    /* block_size * count that does not fit in size_t. */
    hook_clear();
    CHECK(e_pool_init(&pool, &a, SIZE_MAX, 2) == 0);
    CHECK(e_pool_init(&pool, &a, SIZE_MAX / 4, 8) == 0);
    CHECK_EQ(g_hook.calls, 2);
    CHECK_EQ(e_arena_used(&a), 0u);
}

/* ---- the engine heap ------------------------------------------------------------------- */

static e_pool g_heap_pool_a;
static e_pool g_heap_pool_b;

static void test_heap_seal(void)
{
    e_mem_stats st;
    uint8_t *pers, *frame;
    size_t pers_used;
    void *b;

    e_mem_init();
    CHECK(!e_mem_is_sealed());
    e_mem_get_stats(&st);
    CHECK_EQ(st.heap_size, (size_t)E_HEAP_SIZE);
    CHECK_EQ(st.persistent_used, 0u);
    CHECK_EQ(st.persistent_cap, (size_t)E_HEAP_SIZE);
    CHECK_EQ(st.frame_cap, 0u);
    CHECK_EQ(st.pool_count, 0u);
    CHECK_EQ(st.overflows, 0u);

    /* No frame memory before the seal. */
    hook_clear();
    CHECK(e_arena_alloc(e_mem_frame(), 4) == NULL);
    CHECK_EQ(g_hook.calls, 1);
    CHECK(g_hook.object == e_mem_frame());

    /* Init phase: persistent allocations and pools. */
    pers = (uint8_t *)e_arena_alloc(e_mem_persistent(), 1000);
    CHECK(pers != NULL && IS_ALIGNED(pers, E_MEM_ALIGN));
    CHECK(e_pool_init(&g_heap_pool_a, e_mem_persistent(), 24, 8) == 1);
    CHECK(e_pool_init(&g_heap_pool_b, e_mem_persistent(), 32, 4) == 1);
    CHECK(e_pool_init(&g_heap_pool_b, e_mem_persistent(), 40, 4) == 1); /* re-init */
    CHECK(e_arena_alloc(e_mem_persistent(), 3) != NULL); /* leaves the top misaligned */
    pers_used = e_arena_used(e_mem_persistent());
    CHECK_EQ(pers_used, 1000u + 8u * 24u + 4u * 32u + 4u * 40u + 3u);

    b = e_pool_get(&g_heap_pool_a);
    CHECK(b != NULL);
    e_pool_get(&g_heap_pool_a);
    e_pool_get(&g_heap_pool_b);
    e_pool_put(&g_heap_pool_a, b);

    e_mem_get_stats(&st);
    CHECK_EQ(st.persistent_used, pers_used);
    CHECK_EQ(st.pool_count, 2u);
    CHECK_EQ(st.pool_blocks, 12u);
    CHECK_EQ(st.pool_blocks_used, 2u);
    CHECK_EQ(st.pool_blocks_high, 3u);
    CHECK_EQ(st.pool_bytes, 8u * 24u + 4u * 40u);
    CHECK_EQ(st.overflows, 1u);

    /* Seal: the rest of the heap becomes the frame arena. */
    e_mem_seal();
    CHECK(e_mem_is_sealed());
    e_mem_get_stats(&st);
    CHECK_EQ(st.persistent_cap, pers_used);
    CHECK_EQ(st.persistent_used, pers_used);
    CHECK_EQ(st.frame_used, 0u);
    CHECK(st.frame_cap <= (size_t)E_HEAP_SIZE - pers_used);
    CHECK(st.frame_cap + E_MEM_ALIGN > (size_t)E_HEAP_SIZE - pers_used);

    /* Persistent allocations are closed. */
    hook_clear();
    CHECK(e_arena_alloc(e_mem_persistent(), 1) == NULL);
    CHECK_EQ(g_hook.calls, 1);
    CHECK(g_hook.object == e_mem_persistent());

    /* The frame arena is aligned and starts after the persistent data. */
    frame = (uint8_t *)e_arena_alloc(e_mem_frame(), 100);
    CHECK(frame != NULL && IS_ALIGNED(frame, E_MEM_ALIGN));
    CHECK(frame >= pers + pers_used);
    CHECK(frame < pers + pers_used + E_MEM_ALIGN);
    CHECK_EQ(e_arena_used(e_mem_frame()), 100u);

    /* Frames: reset each frame, the high-water mark is the largest frame. */
    e_mem_frame_reset();
    CHECK(e_arena_alloc(e_mem_frame(), 300) == frame);
    e_mem_frame_reset();
    CHECK(e_arena_alloc(e_mem_frame(), 50) == frame);
    e_mem_get_stats(&st);
    CHECK_EQ(st.frame_used, 50u);
    CHECK_EQ(st.frame_high, 300u);

    /* The whole frame arena can be used, and not one byte more. */
    e_mem_frame_reset();
    hook_clear();
    CHECK(e_arena_alloc_aligned(e_mem_frame(), st.frame_cap, 1) == frame);
    CHECK(e_arena_alloc_aligned(e_mem_frame(), 1, 1) == NULL);
    CHECK_EQ(g_hook.calls, 1);
    e_mem_get_stats(&st);
    CHECK_EQ(st.frame_high, st.frame_cap);
    CHECK_EQ(st.overflows, 3u);

    /* Persistent memory survives frames. */
    memset(pers, 0x5A, 1000);
    e_mem_frame_reset();
    e_arena_alloc(e_mem_frame(), 64);
    CHECK_EQ(pers[999], 0x5A);

#ifndef E_DEBUG
    /* Sealing twice is ignored. */
    {
        size_t cap = st.frame_cap;
        e_mem_seal();
        e_mem_get_stats(&st);
        CHECK_EQ(st.frame_cap, cap);
    }
#endif

    /* e_mem_init starts over. */
    e_mem_init();
    e_mem_get_stats(&st);
    CHECK(!e_mem_is_sealed());
    CHECK_EQ(st.persistent_cap, (size_t)E_HEAP_SIZE);
    CHECK_EQ(st.persistent_used, 0u);
    CHECK_EQ(st.frame_cap, 0u);
    CHECK_EQ(st.frame_high, 0u);
    CHECK_EQ(st.pool_count, 0u);
    CHECK_EQ(st.overflows, 0u);
    CHECK(e_arena_alloc(e_mem_persistent(), 1) == pers);

    /* Sealing an empty persistent arena gives the whole heap to the frame arena. */
    e_mem_init();
    e_mem_seal();
    e_mem_get_stats(&st);
    CHECK_EQ(st.frame_cap, (size_t)E_HEAP_SIZE);
    CHECK_EQ(st.persistent_cap, 0u);
}

static void test_hook_install(void)
{
    e_mem_overflow_fn prev = e_mem_set_overflow_hook(NULL);
    CHECK(prev == record_hook);
    prev = e_mem_set_overflow_hook(record_hook);
    CHECK(prev != NULL && prev != record_hook); /* the default hook */
}

int main(void)
{
    e_mem_set_overflow_hook(record_hook);

    test_arena_alignment();
    test_arena_mark_reset();
    test_arena_overflow();
    test_no_write_outside();
    test_pool();
    test_pool_init_failure();
    test_heap_seal();
    test_hook_install();

    printf("test_memory: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
