/*
 * test_world.c - tests for src/engine/world/e_world.h: cells and borders, height and slopes,
 * active chunks, box movement and collisions, raycast.
 *
 * The maps are hand-written here with the real e_assets.h types. Map A is 2 x 2
 * chunks (64 m x 64 m); cell coordinates below are global (0-31):
 *
 *   block        SOLID 3 m, cells x 8-9,  z 4-5   (X 16-20 m, Z 8-12 m)
 *   corner       SOLID 3 m, cells x 14, z 0-3 and x 11-14, z 4: an inner
 *                corner at X 28 m, Z 8 m, opening towards -X / -Z
 *   steps        floors at cell x 4: z 8 -> 0.25 m, z 10 -> 0.5 m, z 12 -> 0.75 m
 *   stairs X     sloped cells x 3-6, z 14, rising east from 0 to 2 m (edges 0,
 *                0.75, 1.25, 1.75, 2 m), then floors of 2 m at x 7-8
 *   thin wall    SOLID 1 m, cells x 26, z 0-7 (one cell thick)
 *   ledge        floor 2 m, cells x 20-23, z 10-13
 *   stairs Z     sloped cells x 5, z 19-21, rising south from 0 to 2 m (edges 0,
 *                0.75, 1.25, 2 m), then a 2 m floor at z 22
 *   steep        a sloped cell x 10, z 20 rising 2.5 m east (51 degrees)
 */
#include "e_test.h"
#include "e_world.h"

/* ------------------------------------------------------------------------- */
/* Maps                                                                      */
/* ------------------------------------------------------------------------- */

#define C(x, z)  ((z) * E_CHUNK_CELLS + (x))
#define WALL(h)  { (h), 1, E_CELL_SOLID, 0 }
#define FLOOR(h) { (h), 0, 0, 0 }
#define SLOPE(top, i) { (top), 2, E_CELL_SLOPED, (i) }
#define STEEP(top, i) { (top), 2, E_CELL_SLOPED | E_CELL_STEEP, (i) }

/* Corners {nw, ne, sw, se} of the sloped cells: the staircases of version 4
 * (E_CELL_STAIR) as the compiler converts them. */
static const e_slope slopes_a_00[4] = {
    { { 0, 3, 0, 3 }, { 255, 255 } }, { { 3, 5, 3, 5 }, { 255, 255 } },
    { { 5, 7, 5, 7 }, { 255, 255 } }, { { 7, 8, 7, 8 }, { 255, 255 } },
};
static const e_slope slopes_a_01[4] = {
    { { 0, 0, 3, 3 }, { 255, 255 } }, { { 3, 3, 5, 5 }, { 255, 255 } },
    { { 5, 5, 8, 8 }, { 255, 255 } }, { { 0, 10, 0, 10 }, { 255, 255 } },
};

/* Chunk (0, 0): cells x 0-15, z 0-15. */
static const e_cell map_a_00[E_CHUNK_CELL_COUNT] = {
    /* block */
    [C(8, 4)] = WALL(12), [C(9, 4)] = WALL(12),
    [C(8, 5)] = WALL(12), [C(9, 5)] = WALL(12),
    /* inner corner */
    [C(14, 0)] = WALL(12), [C(14, 1)] = WALL(12), [C(14, 2)] = WALL(12),
    [C(14, 3)] = WALL(12),
    [C(11, 4)] = WALL(12), [C(12, 4)] = WALL(12), [C(13, 4)] = WALL(12),
    [C(14, 4)] = WALL(12),
    /* single steps */
    [C(4, 8)] = FLOOR(1), [C(4, 10)] = FLOOR(2), [C(4, 12)] = FLOOR(3),
    /* staircase along +X */
    [C(3, 14)] = SLOPE(3, 0), [C(4, 14)] = SLOPE(5, 1), [C(5, 14)] = SLOPE(7, 2),
    [C(6, 14)] = SLOPE(8, 3), [C(7, 14)] = FLOOR(8), [C(8, 14)] = FLOOR(8),
};

/* Chunk (1, 0): global cells x 16-31, z 0-15 (local x = global - 16). */
static const e_cell map_a_10[E_CHUNK_CELL_COUNT] = {
    /* thin wall at global x 26 */
    [C(10, 0)] = WALL(4), [C(10, 1)] = WALL(4), [C(10, 2)] = WALL(4),
    [C(10, 3)] = WALL(4), [C(10, 4)] = WALL(4), [C(10, 5)] = WALL(4),
    [C(10, 6)] = WALL(4), [C(10, 7)] = WALL(4),
    /* ledge at global x 20-23, z 10-13 */
    [C(4, 10)] = FLOOR(8), [C(5, 10)] = FLOOR(8), [C(6, 10)] = FLOOR(8), [C(7, 10)] = FLOOR(8),
    [C(4, 11)] = FLOOR(8), [C(5, 11)] = FLOOR(8), [C(6, 11)] = FLOOR(8), [C(7, 11)] = FLOOR(8),
    [C(4, 12)] = FLOOR(8), [C(5, 12)] = FLOOR(8), [C(6, 12)] = FLOOR(8), [C(7, 12)] = FLOOR(8),
    [C(4, 13)] = FLOOR(8), [C(5, 13)] = FLOOR(8), [C(6, 13)] = FLOOR(8), [C(7, 13)] = FLOOR(8),
};

/* Chunk (0, 1): global cells x 0-15, z 16-31 (local z = global - 16). */
static const e_cell map_a_01[E_CHUNK_CELL_COUNT] = {
    /* staircase along +Z at global x 5, z 19-21, then a 2 m floor at z 22 */
    [C(5, 3)] = SLOPE(3, 0), [C(5, 4)] = SLOPE(5, 1), [C(5, 5)] = SLOPE(8, 2),
    [C(5, 6)] = FLOOR(8),
    /* steep cell at global x 10, z 20 */
    [C(10, 4)] = STEEP(10, 3),
};

static const e_cell map_flat[E_CHUNK_CELL_COUNT] = { FLOOR(0) };

#define CHUNK_S(cells, slopes, n) \
    { (cells), NULL, NULL, NULL, (slopes), NULL, 0, 0, 0, { 0, 0, 0 }, { 0, 0, 0 }, 0, 0, (n), 0, 0 }
#define CHUNK(cells) CHUNK_S(cells, NULL, 0)

static const e_chunk map_a_chunks[4] = {
    CHUNK_S(map_a_00, slopes_a_00, 4), CHUNK(map_a_10), CHUNK_S(map_a_01, slopes_a_01, 4),
    CHUNK(map_flat),
};

static const e_game_data map_a = {
    .version = E_ASSETS_VERSION,
    .chunks = map_a_chunks,
    .chunks_w = 2,
    .chunks_h = 2,
};

/* Map B: 5 x 4 flat chunks, for the active set. */
static const e_chunk map_b_chunks[20] = {
    CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat),
    CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat),
    CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat),
    CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat), CHUNK(map_flat),
};

static const e_game_data map_b = {
    .version = E_ASSETS_VERSION,
    .chunks = map_b_chunks,
    .chunks_w = 5,
    .chunks_h = 4,
};

/* Map C: a single chunk. */
static const e_game_data map_c = {
    .version = E_ASSETS_VERSION,
    .chunks = map_a_chunks,
    .chunks_w = 1,
    .chunks_h = 1,
};

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

#define FXD(v) ((e_fx)((v) * 65536.0))
#define TOD(v) ((double)(v) / 65536.0)
#define DT     E_FX_FRAC(1, 30)
#define HW     E_FX_FRAC(2, 5)     /* 0.4 m half-width */

static e_world world_a(void)
{
    e_world w;
    e_world_init(&w, &map_a);
    return w;
}

static e_body body_at(e_fx x, e_fx y, e_fx z, e_fx half_w)
{
    e_body b;
    b.x = x;
    b.y = y;
    b.z = z;
    b.vy = 0;
    b.half_w = half_w;
    b.height = E_FX_FRAC(9, 5);
    b.on_ground = 1;
    return b;
}

/* Walks (dx, dz) metres in `frames` equal frames of DT. Returns the number of
 * frames in which the body was not on the ground. */
static int walk(const e_world *w, e_body *b, e_fx dx, e_fx dz, int frames)
{
    int i, air = 0;
    for (i = 0; i < frames; ++i) {
        e_fx fx = dx / frames, fz = dz / frames;
        if (i == frames - 1) {
            fx = dx - fx * (frames - 1);
            fz = dz - fz * (frames - 1);
        }
        e_world_move_box(w, b, fx, fz, DT);
        if (!b->on_ground) air++;
    }
    return air;
}

/* 1 if the footprint of b overlaps a cell whose top is above y + E_STEP_MAX. */
static int overlaps_blocking(const e_world *w, const e_body *b)
{
    int cx0 = (int)((b->x - b->half_w) >> E_CELL_SHIFT);
    int cx1 = (int)((b->x + b->half_w - 1) >> E_CELL_SHIFT);
    int cz0 = (int)((b->z - b->half_w) >> E_CELL_SHIFT);
    int cz1 = (int)((b->z + b->half_w - 1) >> E_CELL_SHIFT);
    int cx, cz;
    for (cz = cz0; cz <= cz1; ++cz) {
        for (cx = cx0; cx <= cx1; ++cx) {
            const e_cell *c = e_world_cell_at(w, cx, cz);
            if (!(c->flags & E_CELL_SLOPED) && e_cell_top(c) > b->y + E_STEP_MAX) return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Cells                                                                     */
/* ------------------------------------------------------------------------- */

E_TEST(init_sizes)
{
    e_world w = world_a();
    E_CHECK(w.data == &map_a);
    E_CHECK_EQ_INT(w.cells_w, 32);
    E_CHECK_EQ_INT(w.cells_h, 32);
    E_CHECK_EQ_INT(w.size_x, E_FX(64));
    E_CHECK_EQ_INT(w.size_z, E_FX(64));
    E_CHECK_EQ_INT(e_world_active_count(&w), 0);
}

E_TEST(cell_access)
{
    e_world w = world_a();
    E_CHECK(e_world_cell_at(&w, 8, 4) == &map_a_00[C(8, 4)]);
    E_CHECK(e_world_cell_at(&w, 15, 15) == &map_a_00[C(15, 15)]);
    E_CHECK(e_world_cell_at(&w, 16, 0) == &map_a_10[C(0, 0)]);
    E_CHECK(e_world_cell_at(&w, 26, 7) == &map_a_10[C(10, 7)]);
    E_CHECK(e_world_cell_at(&w, 5, 19) == &map_a_01[C(5, 3)]);
    E_CHECK(e_world_cell_at(&w, 31, 31) == &map_flat[C(15, 15)]);
    E_CHECK_EQ_INT(e_world_cell_at(&w, 8, 4)->flags, E_CELL_SOLID);
    E_CHECK_EQ_INT(e_world_cell_at(&w, 8, 4)->height, 12);

    /* by position: cell (x, z) covers [2x, 2x + 2) */
    E_CHECK(e_world_cell_at_pos(&w, E_FX(16), E_FX(8)) == &map_a_00[C(8, 4)]);
    E_CHECK(e_world_cell_at_pos(&w, E_FX(16) - 1, E_FX(8)) == &map_a_00[C(7, 4)]);
    E_CHECK(e_world_cell_at_pos(&w, E_FX(20) - 1, E_FX(12) - 1) == &map_a_00[C(9, 5)]);
    E_CHECK(e_world_cell_at_pos(&w, E_FX(53), E_FX(15)) == &map_a_10[C(10, 7)]);
}

E_TEST(cell_border)
{
    e_world w = world_a();
    const e_cell *border = e_world_cell_at(&w, -1, 0);
    E_CHECK_EQ_INT(border->flags & E_CELL_SOLID, E_CELL_SOLID);
    E_CHECK_EQ_INT(border->height, E_WORLD_BORDER_HEIGHT);
    E_CHECK(e_world_cell_at(&w, 0, -1) == border);
    E_CHECK(e_world_cell_at(&w, 32, 0) == border);
    E_CHECK(e_world_cell_at(&w, 0, 32) == border);
    E_CHECK(e_world_cell_at(&w, -100000, 100000) == border);
    E_CHECK(e_world_cell_at_pos(&w, -1, E_FX(3)) == border);
    E_CHECK(e_world_cell_at_pos(&w, E_FX(64), E_FX(3)) == border);
    E_CHECK(e_world_cell_at_pos(&w, E_FX(64) - 1, E_FX(64) - 1) == &map_flat[C(15, 15)]);
    E_CHECK(e_world_height_at(&w, E_FX(-3), E_FX(3)) == E_FX_FRAC(255, 4));
}

/* ------------------------------------------------------------------------- */
/* Height and slopes                                                         */
/* ------------------------------------------------------------------------- */

E_TEST(height_plain_cells)
{
    e_world w = world_a();
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(1), E_FX(1)), 0);
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(17), E_FX(9)), E_FX(3));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(9), E_FX(17)), E_FX_FRAC(1, 4));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(9), E_FX(21)), E_FX_FRAC(1, 2));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(9), E_FX(25)), E_FX_FRAC(3, 4));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(41), E_FX(21)), E_FX(2));
}

E_TEST(height_stairs_x)
{
    e_world w = world_a();
    e_fx z = E_FX(29), x, prev;
    /* cell 3 (X 6-8): from the ground (0) to half way to the next step (0.75) */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(6), z), 0);
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(7), z), E_FX_FRAC(3, 8));
    /* cell 4 (X 8-10): 0.75 -> 1.25 */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(8), z), E_FX_FRAC(3, 4));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(9), z), E_FX(1));
    /* cell 6 (X 12-14): 1.75 -> the 2 m platform */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(12), z), E_FX_FRAC(7, 4));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(14), z), E_FX(2));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(15), z), E_FX(2));
    /* the sides of the staircase do not slope */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(9), E_FX(28)), E_FX(1));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(9), E_FX(30) - 1), E_FX(1));

    /* continuous and rising from X 4 to 16 */
    prev = e_world_height_at(&w, E_FX(4), z);
    for (x = E_FX(4); x <= E_FX(16); x += E_FX_FRAC(1, 64)) {
        e_fx h = e_world_height_at(&w, x, z);
        E_CHECK(h >= prev);
        E_CHECK(h - prev <= E_FX_FRAC(1, 64));
        prev = h;
    }
}

E_TEST(height_stairs_z)
{
    e_world w = world_a();
    e_fx x = E_FX(11), z, prev;
    E_CHECK_EQ_INT(e_world_height_at(&w, x, E_FX(38)), 0);
    E_CHECK_EQ_INT(e_world_height_at(&w, x, E_FX(39)), E_FX_FRAC(3, 8));
    E_CHECK_EQ_INT(e_world_height_at(&w, x, E_FX(40)), E_FX_FRAC(3, 4));
    E_CHECK_EQ_INT(e_world_height_at(&w, x, E_FX(44)), E_FX(2));
    /* along X across the Z staircase, no slope */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(10), E_FX(41)), E_FX(1));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(12) - 1, E_FX(41)), E_FX(1));
    prev = e_world_height_at(&w, x, E_FX(36));
    for (z = E_FX(36); z < E_FX(46); z += E_FX_FRAC(1, 64)) {
        e_fx h = e_world_height_at(&w, x, z);
        E_CHECK(h >= prev && h - prev <= E_FX_FRAC(1, 64));
        prev = h;
    }
}

/* ------------------------------------------------------------------------- */
/* Active chunks                                                             */
/* ------------------------------------------------------------------------- */

static void check_active(const e_world *w, int x0, int z0, int x1, int z1)
{
    uint32_t i = 0;
    int cx, cz;
    E_CHECK_EQ_INT(e_world_active_count(w), (x1 - x0) * (z1 - z0));
    for (cz = z0; cz < z1; ++cz) {
        for (cx = x0; cx < x1; ++cx) {
            int gx = -1, gz = -1;
            const e_chunk *ch = e_world_active_chunk(w, i++, &gx, &gz);
            E_CHECK(ch == &w->data->chunks[cz * w->chunks_w + cx]);
            E_CHECK_EQ_INT(gx, cx);
            E_CHECK_EQ_INT(gz, cz);
        }
    }
}

E_TEST(active_chunks)
{
    e_world w;
    e_world_init(&w, &map_b);   /* 5 x 4 chunks, 160 m x 128 m */

    e_world_update_active(&w, E_FX(1), E_FX(1));              /* corner (0, 0) */
    check_active(&w, 0, 0, 2, 2);
    e_world_update_active(&w, E_FX(159), E_FX(127));          /* corner (4, 3) */
    check_active(&w, 3, 2, 5, 4);
    e_world_update_active(&w, E_FX(159), E_FX(1));            /* corner (4, 0) */
    check_active(&w, 3, 0, 5, 2);
    e_world_update_active(&w, E_FX(1), E_FX(127));            /* corner (0, 3) */
    check_active(&w, 0, 2, 2, 4);
    e_world_update_active(&w, E_FX(80), E_FX(1));             /* top edge */
    check_active(&w, 1, 0, 4, 2);
    e_world_update_active(&w, E_FX(80), E_FX(48));            /* inside, chunk (2, 1) */
    check_active(&w, 1, 0, 4, 3);
    e_world_update_active(&w, E_FX(95), E_FX(63));            /* same chunk: unchanged */
    check_active(&w, 1, 0, 4, 3);
    e_world_update_active(&w, E_FX(96), E_FX(64));            /* chunk (3, 2) */
    check_active(&w, 2, 1, 5, 4);
    e_world_update_active(&w, E_FX(-500), E_FX(-500));        /* outside: nearest chunk */
    check_active(&w, 0, 0, 2, 2);
    e_world_update_active(&w, E_FX(5000), E_FX(64));
    check_active(&w, 3, 1, 5, 4);

    e_world_init(&w, &map_c);   /* 1 x 1 */
    e_world_update_active(&w, E_FX(16), E_FX(16));
    check_active(&w, 0, 0, 1, 1);
    E_CHECK(e_world_active_chunk(&w, 0, NULL, NULL) == &map_a_chunks[0]);
    E_EXPECT_ASSERT(e_world_active_chunk(&w, 1, NULL, NULL));
}

/* ------------------------------------------------------------------------- */
/* Movement                                                                  */
/* ------------------------------------------------------------------------- */

E_TEST(move_free_and_rest)
{
    e_world w = world_a();
    e_body b = body_at(E_FX(3), 0, E_FX(3), HW);
    int air = walk(&w, &b, E_FX(2), E_FX(1), 30);
    E_CHECK_EQ_INT(b.x, E_FX(5));
    E_CHECK_EQ_INT(b.z, E_FX(4));
    E_CHECK_EQ_INT(b.y, 0);
    E_CHECK_EQ_INT(b.vy, 0);
    E_CHECK_EQ_INT(air, 0);
}

E_TEST(move_wall_slide)
{
    e_world w = world_a();
    /* West of the block (X 16-20, Z 8-12), pushing +X and sliding +Z. */
    e_body b = body_at(E_FX(14), 0, E_FX(9), HW);
    walk(&w, &b, E_FX(3), E_FX(1), 10);
    E_CHECK_EQ_INT(b.x, E_FX(16) - HW);
    E_CHECK_EQ_INT(b.z, E_FX(10));
    E_CHECK_EQ_INT(b.y, 0);
    E_CHECK(!overlaps_blocking(&w, &b));

    /* South of the block, pushing -Z (north) and sliding -X. */
    b = body_at(E_FX(18), 0, E_FX(14), HW);
    walk(&w, &b, -E_FX(1), -E_FX(5), 10);
    E_CHECK_EQ_INT(b.z, E_FX(12) + HW);
    E_CHECK_EQ_INT(b.x, E_FX(17));

    /* Pushing -X into the east face. */
    b = body_at(E_FX(22), 0, E_FX(11), HW);
    walk(&w, &b, -E_FX(4), 0, 4);
    E_CHECK_EQ_INT(b.x, E_FX(20) + HW);

    /* Pushing +Z into the north face in one big move. */
    b = body_at(E_FX(18), 0, E_FX(5), HW);
    e_world_move_box(&w, &b, 0, E_FX(9), DT);
    E_CHECK_EQ_INT(b.z, E_FX(8) - HW);
}

E_TEST(move_corners)
{
    e_world w = world_a();
    /* Inner corner at X 28, Z 8: walls to the east (x >= 28) and the south
     * (z >= 8). Walking diagonally into it ends flush with both walls. */
    e_body b = body_at(E_FX(25), 0, E_FX(5), E_FX_HALF);
    walk(&w, &b, E_FX(4), E_FX(4), 8);
    E_CHECK_EQ_INT(b.x, E_FX(28) - E_FX_HALF);
    E_CHECK_EQ_INT(b.z, E_FX(8) - E_FX_HALF);
    E_CHECK(!overlaps_blocking(&w, &b));

    /* Outer corner of the block (its north-west corner at X 16, Z 8): a body
     * whose footprint would clip the corner diagonally is stopped on X only
     * and keeps sliding along Z past the wall face. */
    b = body_at(E_FX(15), 0, E_FX(7), HW);
    walk(&w, &b, E_FX(1), E_FX(4), 8);
    E_CHECK_EQ_INT(b.x, E_FX(16) - HW);
    E_CHECK_EQ_INT(b.z, E_FX(11));
    E_CHECK(!overlaps_blocking(&w, &b));

    /* Moving away from the corner diagonally is free. */
    b = body_at(E_FX(16) - HW, 0, E_FX(8) - HW, HW);
    walk(&w, &b, -E_FX(2), -E_FX(2), 4);
    E_CHECK_EQ_INT(b.x, E_FX(14) - HW);
    E_CHECK_EQ_INT(b.z, E_FX(6) - HW);
}

E_TEST(move_step_up)
{
    e_world w = world_a();
    /* 0.25 m step: cell (4, 8), Z 16-18 */
    e_body b = body_at(E_FX(5), 0, E_FX(17), HW);
    walk(&w, &b, E_FX(4), 0, 20);
    E_CHECK_EQ_INT(b.x, E_FX(9));
    E_CHECK_EQ_INT(b.y, E_FX_FRAC(1, 4));
    E_CHECK(b.on_ground);

    /* 0.5 m step: cell (4, 10) */
    b = body_at(E_FX(5), 0, E_FX(21), HW);
    walk(&w, &b, E_FX(4), 0, 20);
    E_CHECK_EQ_INT(b.x, E_FX(9));
    E_CHECK_EQ_INT(b.y, E_FX_FRAC(1, 2));
    E_CHECK(b.on_ground);

    /* 0.75 m step: cell (4, 12) blocks */
    b = body_at(E_FX(5), 0, E_FX(25), HW);
    walk(&w, &b, E_FX(4), 0, 20);
    E_CHECK_EQ_INT(b.x, E_FX(8) - HW);
    E_CHECK_EQ_INT(b.y, 0);

    /* ... but not once the body stands 0.25 m higher (jumped onto a crate) */
    b = body_at(E_FX(5), E_FX_FRAC(1, 4), E_FX(25), HW);
    e_world_move_box(&w, &b, E_FX(4), 0, 0);
    E_CHECK_EQ_INT(b.x, E_FX(9));
    E_CHECK_EQ_INT(b.y, E_FX_FRAC(3, 4));

    /* Walking off the 0.5 m step sticks to the ground: never airborne. */
    b = body_at(E_FX(9), E_FX_FRAC(1, 2), E_FX(21), HW);
    E_CHECK_EQ_INT(walk(&w, &b, E_FX(3), 0, 20), 0);
    E_CHECK_EQ_INT(b.y, 0);
}

E_TEST(move_stairs)
{
    e_world w = world_a();
    e_body b = body_at(E_FX(4), 0, E_FX(29), HW);
    int i, air = 0;
    e_fx prev = 0;
    /* Up the X staircase to the platform, 0.1 m per frame, smoothly. */
    for (i = 0; i < 110; ++i) {
        e_world_move_box(&w, &b, E_FX_FRAC(1, 10), 0, DT);
        if (!b.on_ground) air++;
        E_CHECK(b.y >= prev && b.y - prev <= E_FX_FRAC(1, 10));
        prev = b.y;
    }
    E_CHECK_EQ_INT(air, 0);
    E_CHECK_NEAR(TOD(b.x), 15.0, 2e-3);
    E_CHECK_EQ_INT(b.y, E_FX(2));
    /* And down again without leaving the ground. */
    E_CHECK_EQ_INT(walk(&w, &b, -E_FX(11), 0, 110), 0);
    E_CHECK_NEAR(TOD(b.x), 4.0, 2e-3);
    E_CHECK_EQ_INT(b.y, 0);

    /* The Z staircase, in one go per metre. */
    b = body_at(E_FX(11), 0, E_FX(36), HW);
    E_CHECK_EQ_INT(walk(&w, &b, 0, E_FX(9), 9), 0);
    E_CHECK_EQ_INT(b.z, E_FX(45));
    E_CHECK_EQ_INT(b.y, E_FX(2));

    /* The staircase seen from its side (from the north, along +Z) is a wall
     * higher than a step at its 1.5 m cell. */
    b = body_at(E_FX(11), 0, E_FX(25), HW);
    walk(&w, &b, 0, E_FX(4), 8);
    E_CHECK_EQ_INT(b.z, E_FX(28) - HW);
    E_CHECK_EQ_INT(b.y, 0);
}

/* A steep cell (a triangle above 45 degrees) is a wall going up, not down. */
E_TEST(move_steep_slope)
{
    e_world w = world_a();
    e_body b = body_at(E_FX(17), 0, E_FX(41), HW);
    /* 2.5 m over 2 m: the surface rises 0.0625 m in the first 0.05 m, less than a
     * step, and still blocks. */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(21), E_FX(41)), E_FX_FRAC(5, 4));
    walk(&w, &b, E_FX(3), 0, 30);
    E_CHECK_EQ_INT(b.x, E_FX(20) - HW);
    E_CHECK_EQ_INT(b.y, 0);
    /* Standing on it, a body walks down (west) and across (north), not up. */
    b = body_at(E_FX(21), e_world_floor_under(&w, E_FX(21), E_FX(41), HW), E_FX(41), HW);
    walk(&w, &b, E_FX_FRAC(1, 2), 0, 5);
    E_CHECK_EQ_INT(b.x, E_FX(21));
    walk(&w, &b, 0, -E_FX_FRAC(1, 2), 5);
    E_CHECK_EQ_INT(b.z, E_FX_FRAC(81, 2));
    walk(&w, &b, -E_FX(3), 0, 30);
    E_CHECK(b.x < E_FX(20) - HW);
    E_CHECK_EQ_INT(b.y, 0);
}

E_TEST(move_fall_and_land)
{
    e_world w = world_a();
    /* On the 2 m ledge (X 40-48, Z 20-28), walking east off its edge. */
    e_body b = body_at(E_FX(46), E_FX(2), E_FX(24), HW);
    int i, air_frames = 0, landed_at = -1;
    e_world_move_box(&w, &b, 0, 0, DT);
    E_CHECK(b.on_ground);
    E_CHECK_EQ_INT(b.y, E_FX(2));
    for (i = 0; i < 60; ++i) {
        e_world_move_box(&w, &b, E_FX_FRAC(1, 10), 0, DT);
        if (!b.on_ground) {
            air_frames++;
            E_CHECK(b.vy < 0);
        } else if (air_frames > 0 && landed_at < 0) {
            landed_at = i;
        }
    }
    E_CHECK(air_frames > 0);
    E_CHECK(landed_at > 0);
    E_CHECK(b.on_ground);
    E_CHECK_EQ_INT(b.y, 0);
    E_CHECK_EQ_INT(b.vy, 0);
    /* 2 m of free fall at 9.81 m/s^2 is about 0.64 s, 19 frames at 30 Hz. */
    E_CHECK(air_frames >= 17 && air_frames <= 21);

    /* Dropped from 5 m above the ledge: lands on its top, 2 m. */
    b = body_at(E_FX(44), E_FX(7), E_FX(24), HW);
    b.on_ground = 0;
    for (i = 0; i < 60; ++i) e_world_move_box(&w, &b, 0, 0, DT);
    E_CHECK_EQ_INT(b.y, E_FX(2));
    E_CHECK(b.on_ground);

    /* Straddling the ledge edge: lands on the highest floor under the footprint. */
    b = body_at(E_FX(40), E_FX(5), E_FX(24), HW);
    b.on_ground = 0;
    for (i = 0; i < 60; ++i) e_world_move_box(&w, &b, 0, 0, DT);
    E_CHECK_EQ_INT(b.y, E_FX(2));
    E_CHECK_EQ_INT(e_world_floor_under(&w, E_FX(40), E_FX(24), HW), E_FX(2));

    /* A jump (vy > 0) leaves the ground and comes back. */
    b = body_at(E_FX(5), 0, E_FX(5), HW);
    b.vy = E_FX(4);
    e_world_move_box(&w, &b, 0, 0, DT);
    E_CHECK(!b.on_ground);
    E_CHECK(b.y > 0);
    for (i = 0; i < 60; ++i) e_world_move_box(&w, &b, 0, 0, DT);
    E_CHECK(b.on_ground);
    E_CHECK_EQ_INT(b.y, 0);
}

E_TEST(move_map_edges)
{
    e_world w = world_a();
    e_body b = body_at(E_FX(1), 0, E_FX(33), HW);
    walk(&w, &b, -E_FX(5), 0, 5);
    E_CHECK_EQ_INT(b.x, HW);
    b = body_at(E_FX(33), 0, E_FX(1), HW);
    walk(&w, &b, 0, -E_FX(5), 5);
    E_CHECK_EQ_INT(b.z, HW);
    b = body_at(E_FX(62), 0, E_FX(62), HW);
    walk(&w, &b, E_FX(5), E_FX(5), 5);
    E_CHECK_EQ_INT(b.x, E_FX(64) - HW);
    E_CHECK_EQ_INT(b.z, E_FX(64) - HW);
    /* the border blocks at any height */
    b = body_at(E_FX(62), E_FX(100), E_FX(40), HW);
    e_world_move_box(&w, &b, E_FX(5), 0, 0);
    E_CHECK_EQ_INT(b.x, E_FX(64) - HW);
}

E_TEST(move_no_tunnelling)
{
    e_world w = world_a();
    /* The thin wall (X 52-54, Z 0-16) in one 20 m move. */
    e_body b = body_at(E_FX(48), 0, E_FX(5), HW);
    e_world_move_box(&w, &b, E_FX(20), 0, DT);
    E_CHECK_EQ_INT(b.x, E_FX(52) - HW);
    /* From the other side. */
    b = body_at(E_FX(60), 0, E_FX(5), HW);
    e_world_move_box(&w, &b, -E_FX(20), E_FX_FRAC(1, 2), DT);
    E_CHECK_EQ_INT(b.x, E_FX(54) + HW);
    E_CHECK_EQ_INT(b.z, E_FX(5) + E_FX_FRAC(1, 2));
    /* A tiny body, diagonally across the wall. */
    b = body_at(E_FX(50), 0, E_FX(5), E_FX_FRAC(1, 20));
    e_world_move_box(&w, &b, E_FX(7), E_FX(3), DT);
    E_CHECK_EQ_INT(b.x, E_FX(52) - E_FX_FRAC(1, 20));
    E_CHECK_EQ_INT(b.z, E_FX(8));
    /* A wide body covering several cells. */
    b = body_at(E_FX(46), 0, E_FX(5), E_FX(3));
    e_world_move_box(&w, &b, E_FX(10), 0, DT);
    E_CHECK_EQ_INT(b.x, E_FX(49));
}

E_TEST(move_random_never_inside)
{
    /* Random walks over map A: the body must never end overlapping a cell
     * higher than a step above its feet, nor leave the map. */
    e_world w = world_a();
    e_body b = body_at(E_FX(2), 0, E_FX(2), HW);
    uint32_t seed = 12345u;
    int i;
    for (i = 0; i < 20000; ++i) {
        e_fx dx, dz;
        seed = seed * 1664525u + 1013904223u;
        dx = (e_fx)((seed >> 8) & 0x3FFFF) - 0x20000;   /* +-2 m */
        seed = seed * 1664525u + 1013904223u;
        dz = (e_fx)((seed >> 8) & 0x3FFFF) - 0x20000;
        e_world_move_box(&w, &b, dx, dz, DT);
        E_REQUIRE(!overlaps_blocking(&w, &b));
        E_REQUIRE(b.x - b.half_w >= 0 && b.x + b.half_w <= E_FX(64));
        E_REQUIRE(b.z - b.half_w >= 0 && b.z + b.half_w <= E_FX(64));
        E_REQUIRE(b.y >= 0 && b.y <= E_FX(3));
    }
}

/* ------------------------------------------------------------------------- */
/* Raycast                                                                   */
/* ------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------- */
/* Volumes (version 6)                                                       */
/* ------------------------------------------------------------------------- */

/* Map D: one flat chunk (ground 0) with
 *   deck     X 10-14, Z 2-12, from 2 m to 2.5 m (a bridge deck)
 *   ramp     X 10-14, Z 12-20, from the ground up to 2.5 m at Z 12 (top falls
 *            0.3125 m per metre southwards)
 *   diamond  a wall turned 45 degrees: corners (24, 6), (22, 8), (24, 10),
 *            (26, 8), 3 m high
 *   zone     X 2-4, Z 2-4, up to 2 m, tag 3, instance 1
 * and two instances, with props on instance 1. */
#define VX(x, z) { E_FX(x), E_FX(z) }
static const e_vxz vol_pts[] = {
    VX(10, 2),  VX(10, 12), VX(14, 12), VX(14, 2),  /* deck */
    VX(10, 12), VX(10, 20), VX(14, 20), VX(14, 12), /* ramp */
    VX(24, 6),  VX(22, 8),  VX(24, 10), VX(26, 8),  /* diamond */
    VX(2, 2),   VX(2, 4),   VX(4, 4),   VX(4, 2),   /* zone */
};
#define FLAT(h) { (h), 0, 0 }
static const e_volume map_d_volumes[4] = {
    { &vol_pts[0], FLAT(E_FX(2)), FLAT(E_FX_FRAC(5, 2)), 0, 4, E_VOL_BLOCKS, 0, { 0, 0, 0 } },
    { &vol_pts[4], FLAT(0), { E_FX_FRAC(5, 2), 0, -E_FX_FRAC(5, 16) }, 0, 4, E_VOL_BLOCKS, 0,
      { 0, 0, 0 } },
    { &vol_pts[8], FLAT(0), FLAT(E_FX(3)), 0, 4, E_VOL_BLOCKS, 0, { 0, 0, 0 } },
    { &vol_pts[12], FLAT(0), FLAT(E_FX(2)), 1, 4, E_VOL_ZONE, 3, { 0, 0, 0 } },
};
static const e_volref map_d_refs[4] = {
    { 0, 5, 1, 6, 5 }, { 1, 5, 6, 6, 9 }, { 2, 11, 3, 12, 4 }, { 3, 1, 1, 1, 1 },
};
static const e_instance map_d_instances[2] = {
    { 0, 3 * 256, 0, 5 * 256, 0, 0, 0, 0, 0 }, { 0, 3 * 256, 256, 3 * 256, 0, 0, 0, 0, 0 },
};
static const e_prop map_d_props[3] = {
    { 1, 1, 0, 42 }, { 1, 2, 0, -5 }, { 1, 4, 0, 7 },
};
static const e_chunk map_d_chunk[1] = {
    { map_flat, map_d_instances, NULL, NULL, NULL, map_d_refs, 0, 2, 0, { 0, 0, 0 },
      { 0, 0, 0 }, 0, 0, 0, 4, 0 },
};
static const e_game_data map_d = {
    .version = E_ASSETS_VERSION,
    .chunks = map_d_chunk,
    .chunks_w = 1,
    .chunks_h = 1,
    .volumes = map_d_volumes,
    .instances = map_d_instances,
    .props = map_d_props,
    .nvolumes = 4,
    .ninstances = 2,
    .nprops = 3,
};
/* (no scenes table: hand-built data) */

static e_world world_d(void)
{
    e_world w;
    e_world_init(&w, &map_d);
    return w;
}

E_TEST(volumes_heights_and_floors)
{
    e_world w = world_d();
    /* The highest surface counts the deck; the floor of feet on the ground does not. */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(12), E_FX(5)), E_FX_FRAC(5, 2));
    E_CHECK_EQ_INT(e_world_floor_at(&w, E_FX(12), E_FX(5), HW, 0), 0);
    E_CHECK_EQ_INT(e_world_floor_at(&w, E_FX(12), E_FX(5), HW, E_FX(2)), E_FX_FRAC(5, 2));
    E_CHECK_EQ_INT(e_world_floor_under(&w, E_FX(12), E_FX(5), HW), E_FX_FRAC(5, 2));
    /* The ramp: 2.5 m at its north end, 1.25 m half way, the ground at its south end. */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(12), E_FX(16)), E_FX_FRAC(5, 4));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(12), E_FX(20)), 0);
    /* Like cells, a base holds its west and north edges, not its east and south ones. */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(10), E_FX(5)), E_FX_FRAC(5, 2));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(14), E_FX(5)), 0);
    /* The diamond, at its centre and outside its corner. */
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(24), E_FX(8)), E_FX(3));
    E_CHECK_EQ_INT(e_world_height_at(&w, E_FX(22) + E_FX_FRAC(1, 4), E_FX(6) + E_FX_FRAC(1, 4)), 0);
}

E_TEST(volumes_walk_under_onto_and_against)
{
    e_world w = world_d();
    e_body b = body_at(E_FX(12), 0, E_FX(1), HW);
    int i;
    /* Under the deck (bottom 2 m, the body is 1.8 m tall): along the whole bridge. */
    E_CHECK_EQ_INT(walk(&w, &b, 0, E_FX(10), 40), 0);
    E_CHECK_EQ_INT(b.z, E_FX(11));
    E_CHECK_EQ_INT(b.y, 0);
    /* A 2.5 m tall body stops at the deck's edge. */
    b = body_at(E_FX(12), 0, E_FX(1), HW);
    b.height = E_FX_FRAC(5, 2);
    walk(&w, &b, 0, E_FX(5), 20);
    E_CHECK_EQ_INT(b.z, E_FX(2) - HW);
    /* Up the ramp from the south onto the deck, then along it above the road. */
    b = body_at(E_FX(12), 0, E_FX(22), HW);
    for (i = 0; i < 150; ++i) e_world_move_box(&w, &b, 0, -E_FX_FRAC(1, 10), DT);
    E_CHECK_NEAR(TOD(b.z), 7.0, 2e-3);
    E_CHECK_EQ_INT(b.y, E_FX_FRAC(5, 2));
    E_CHECK(b.on_ground);
    /* The diamond: from the west along Z 8, flush against its west corner. */
    b = body_at(E_FX(18), 0, E_FX(8), HW);
    walk(&w, &b, E_FX(6), 0, 24);
    E_CHECK_EQ_INT(b.x, E_FX(22) - HW);
    /* Further north, its slanted side: the footprint's band Z 6.6-7.4 meets it at X 22.6. */
    b = body_at(E_FX(18), 0, E_FX(7), HW);
    walk(&w, &b, E_FX(6), 0, 24);
    E_CHECK_NEAR(TOD(b.x), 22.6 - 0.4, 1e-4);
}

E_TEST(volumes_stop_a_jump_and_the_ray)
{
    e_world w = world_d();
    e_body b = body_at(E_FX(12), 0, E_FX(6), HW);
    e_fx t, head = 0;
    int i, stopped = 0;
    /* Jumping under the deck: the head rises to its bottom (2 m), not past it. */
    b.vy = E_FX(6);
    for (i = 0; i < 10; ++i) {
        e_fx vy = b.vy;
        e_world_move_box(&w, &b, 0, 0, DT);
        head = e_fxmax(head, b.y + b.height);
        stopped |= vy > E_FX(1) && b.vy == 0;
    }
    E_CHECK_EQ_INT(head, E_FX(2));
    E_CHECK(stopped);
    /* The ray: into the deck's side, under it, and into the diamond. */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(12), FXD(2.2), 0), e_v3(E_FX(12), FXD(2.2), E_FX(6)), &t));
    E_CHECK_NEAR(TOD(t), 2.0 / 6.0, 1e-4);
    E_CHECK(!e_world_raycast(&w, e_v3(E_FX(12), E_FX(1), 0), e_v3(E_FX(12), E_FX(1), E_FX(10)), &t));
    E_CHECK_EQ_INT(t, E_FX_ONE);
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(18), E_FX(1), E_FX(8)), e_v3(E_FX(28), E_FX(1), E_FX(8)), &t));
    E_CHECK_NEAR(TOD(t), 0.4, 1e-4);
    /* Falling onto the deck from above. */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(12), E_FX(5), E_FX(5)), e_v3(E_FX(12), E_FX(1), E_FX(5)), &t));
    E_CHECK_NEAR(TOD(t), 2.5 / 4.0, 1e-4);
}

E_TEST(volumes_zones_props_instances)
{
    e_world w = world_d();
    e_world_zone z[2];
    int32_t v = 0;
    e_vec3 p;
    E_CHECK_EQ_INT(e_world_zones_at(&w, e_v3(E_FX(3), E_FX(1), E_FX(3)), z, 2), 1);
    E_CHECK_EQ_INT(z[0].tag, 3);
    E_CHECK_EQ_INT(z[0].instance, 1);
    E_CHECK(z[0].volume == &map_d_volumes[3]);
    E_CHECK_EQ_INT(e_world_zones_at(&w, e_v3(E_FX(3), E_FX(3), E_FX(3)), z, 2), 0);
    E_CHECK_EQ_INT(e_world_zones_at(&w, e_v3(E_FX(5), E_FX(1), E_FX(3)), z, 2), 0);
    /* The deck blocks but is no zone. */
    E_CHECK_EQ_INT(e_world_zones_at(&w, e_v3(E_FX(12), E_FX(2), E_FX(5)), z, 2), 0);
    E_CHECK(e_world_prop(&w, 1, 2, &v));
    E_CHECK_EQ_INT(v, -5);
    E_CHECK(e_world_prop(&w, 1, 4, &v));
    E_CHECK_EQ_INT(v, 7);
    E_CHECK(!e_world_prop(&w, 1, 3, &v));
    E_CHECK(!e_world_prop(&w, 0, 1, &v));
    E_CHECK_EQ_INT(v, 7);
    E_CHECK(e_world_instance(&w, 1, &p) == &map_d_instances[1]);
    E_CHECK_EQ_INT(p.x, E_FX(3));
    E_CHECK_EQ_INT(p.y, E_FX(1));
    E_CHECK_EQ_INT(p.z, E_FX(3));
}

E_TEST(raycast_basic)
{
    e_world w = world_a();
    e_fx t = -1;
    /* Into the west face of the block at X 16: t = 6 / 20. */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(10), E_FX(1), E_FX(10)),
                            e_v3(E_FX(30), E_FX(1), E_FX(10)), &t));
    E_CHECK_EQ_INT(t, (e_fx)((6 * 65536) / 20));
    /* Above everything: no hit, t = 1. */
    E_CHECK(!e_world_raycast(&w, e_v3(E_FX(10), E_FX(4), E_FX(10)),
                             e_v3(E_FX(30), E_FX(4), E_FX(10)), &t));
    E_CHECK_EQ_INT(t, E_FX_ONE);
    /* Straight down onto the ground: y = 0 half way. */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(3), E_FX(2), E_FX(3)),
                            e_v3(E_FX(3), -E_FX(2), E_FX(3)), &t));
    E_CHECK_EQ_INT(t, E_FX_HALF);
    /* Starting below a top: t = 0. */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(17), E_FX(1), E_FX(9)),
                            e_v3(E_FX(3), E_FX(1), E_FX(3)), &t));
    E_CHECK_EQ_INT(t, 0);
    /* Grazing exactly at the top height does not hit. */
    E_CHECK(!e_world_raycast(&w, e_v3(E_FX(10), E_FX(3), E_FX(10)),
                             e_v3(E_FX(26), E_FX(3), E_FX(10)), NULL));
    /* Falling onto the top of the block (3 m) from 5 m: t = 0.5 at X 18. */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(14), E_FX(5), E_FX(10)),
                            e_v3(E_FX(22), E_FX(1), E_FX(10)), &t));
    E_CHECK_EQ_INT(t, E_FX_HALF);
    /* Leaving the map: the border at X 64. */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(60), E_FX(1), E_FX(60)),
                            e_v3(E_FX(70), E_FX(1), E_FX(60)), &t));
    E_CHECK_EQ_INT(t, (e_fx)((4 * 65536) / 10));
    /* A zero-length ray. */
    E_CHECK(!e_world_raycast(&w, e_v3(E_FX(3), E_FX(1), E_FX(3)),
                             e_v3(E_FX(3), E_FX(1), E_FX(3)), &t));
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(17), E_FX(1), E_FX(9)),
                            e_v3(E_FX(17), E_FX(1), E_FX(9)), &t));
    E_CHECK_EQ_INT(t, 0);
    /* Diagonal, negative directions, into the thin wall's east face (X 54). */
    E_CHECK(e_world_raycast(&w, e_v3(E_FX(60), E_FX_HALF, E_FX(12)),
                            e_v3(E_FX(50), E_FX_HALF, E_FX(2)), &t));
    E_CHECK_EQ_INT(t, (e_fx)((6 * 65536) / 10));
}

/* Sampled reference: the first of N + 1 evenly spaced points that is below the
 * top of the cell containing it. Returns -1 when none is. */
static double ref_raycast(const e_world *w, e_vec3 a, e_vec3 b, int n)
{
    double ax = TOD(a.x), ay = TOD(a.y), az = TOD(a.z);
    double dx = TOD(b.x) - ax, dy = TOD(b.y) - ay, dz = TOD(b.z) - az;
    int k;
    for (k = 0; k <= n; ++k) {
        double t = (double)k / n;
        double x = ax + dx * t, y = ay + dy * t, z = az + dz * t;
        double fx = x / 2.0, fz = z / 2.0;
        int cx = (int)fx, cz = (int)fz;
        if (fx < cx) cx--;
        if (fz < cz) cz--;
        if (y < TOD(e_cell_top(e_world_cell_at(w, cx, cz)))) return t;
    }
    return -1.0;
}

E_TEST(raycast_vs_reference)
{
    e_world w = world_a();
    uint32_t seed = 777u;
    const int n = 20000;
    int i, hits = 0, mismatches = 0;
    double max_err = 0;
    for (i = 0; i < 3000; ++i) {
        e_vec3 a, b;
        e_fx t;
        int hit;
        double ref;
        e_fx *coords[6];
        int k;
        coords[0] = &a.x; coords[1] = &a.y; coords[2] = &a.z;
        coords[3] = &b.x; coords[4] = &b.y; coords[5] = &b.z;
        for (k = 0; k < 6; ++k) {
            seed = seed * 1664525u + 1013904223u;
            if (k % 3 == 1) {
                /* heights from -0.5 to 4.5 m */
                *coords[k] = (e_fx)(seed % (uint32_t)E_FX(5)) - E_FX_HALF;
            } else {
                /* X / Z from -4 to 68 m: some rays leave the map */
                *coords[k] = (e_fx)(seed % (uint32_t)E_FX(72)) - E_FX(4);
            }
        }
        /* keep rays short like the camera's (at most ~12 m in X/Z) */
        b.x = a.x + (b.x - a.x) / 6;
        b.z = a.z + (b.z - a.z) / 6;
        hit = e_world_raycast(&w, a, b, &t);
        ref = ref_raycast(&w, a, b, n);
        if (hit != (ref >= 0)) {
            mismatches++;
            continue;
        }
        if (hit) {
            double err = TOD(t) - ref;
            if (err < 0) err = -err;
            if (err > max_err) max_err = err;
            hits++;
            /* the engine is exact: never after the sample, at most one
             * sample interval before it */
            E_CHECK(TOD(t) <= ref + 1.0 / 65536);
            E_CHECK(TOD(t) >= ref - 1.0 / n - 2.0 / 65536);
        }
    }
    printf("  raycast: %d hits of 3000, %d mismatches, max |t - ref| = %.6f\n", hits,
           mismatches, max_err);
    E_CHECK(hits > 300);
    /* a hit/miss mismatch can only come from a graze thinner than a sample */
    E_CHECK(mismatches <= 3);
}
