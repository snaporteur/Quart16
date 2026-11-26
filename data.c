/*
 * data.c - the game data.
 *
 * STUB written by hand in task T0, to be replaced by the output of compiler/
 * (task T3). It is a minimal but complete and valid e_game_data, so that the
 * engine, the world code (T6) and the pipeline (T7) have something to read
 * before the compiler lands:
 *   - one palette: RGB332 (index bits rrrgggbb), with its full light/fog LUT
 *     computed at compile time by the macros below;
 *   - four flat materials (ground, cube, wall, stairs), no texture;
 *   - one mesh, a 2 m cube standing on its pivot, and one prefab using it;
 *   - a 1 x 1 chunk map: flat ground, a 3 m solid block, a staircase of
 *     0.5 m steps up to a 2 m platform, and two cube instances.
 */
#include "data.h"

/* ------------------------------------------------------------------------- */
/* Palette and shade LUT                                                     */
/* ------------------------------------------------------------------------- */

#define STUB_SKY_R 120
#define STUB_SKY_G 170
#define STUB_SKY_B 230
#define STUB_AMBIENT 64     /* light of faces turned away from the sun */

/* RGB332 palette index -> 8-bit components. */
#define PAL_R(i) (((((i) >> 5) & 7) * 255) / 7)
#define PAL_G(i) (((((i) >> 2) & 7) * 255) / 7)
#define PAL_B(i) (((i) & 3) * 85)

/* Light level l scales a component from 1/4 (l = 0) to 1 (l = 7). */
#define LIT(c, l) (((c) * (64 + (192 * (l)) / (E_LIGHT_LEVELS - 1))) / 256)
/* Fog level f blends towards the sky component s by f / 7. */
#define FOG(c, s, f) (((c) * (E_FOG_LEVELS - 1 - (f)) + (s) * (f)) / (E_FOG_LEVELS - 1))

#define SHADE(f, l, i)                          \
    E_RGB(FOG(LIT(PAL_R(i), l), STUB_SKY_R, f), \
          FOG(LIT(PAL_G(i), l), STUB_SKY_G, f), \
          FOG(LIT(PAL_B(i), l), STUB_SKY_B, f))

/* Repeat m(f, l, i) for 256 consecutive indices i. */
#define REP4(m, f, l, i)   m(f, l, (i)) m(f, l, (i) + 1) m(f, l, (i) + 2) m(f, l, (i) + 3)
#define REP16(m, f, l, i)  REP4(m, f, l, i) REP4(m, f, l, (i) + 4) \
                           REP4(m, f, l, (i) + 8) REP4(m, f, l, (i) + 12)
#define REP64(m, f, l, i)  REP16(m, f, l, i) REP16(m, f, l, (i) + 16) \
                           REP16(m, f, l, (i) + 32) REP16(m, f, l, (i) + 48)
#define REP256(m, f, l)    REP64(m, f, l, 0) REP64(m, f, l, 64) \
                           REP64(m, f, l, 128) REP64(m, f, l, 192)

#define SHADE_ENTRY(f, l, i) SHADE(f, l, i),
#define BASE_ENTRY(f, l, i)  E_RGB(PAL_R(i), PAL_G(i), PAL_B(i)),

#define SHADE_ROW(f, l) REP256(SHADE_ENTRY, f, l)
#define SHADE_FOG(f)                                            \
    SHADE_ROW(f, 0) SHADE_ROW(f, 1) SHADE_ROW(f, 2) SHADE_ROW(f, 3) \
    SHADE_ROW(f, 4) SHADE_ROW(f, 5) SHADE_ROW(f, 6) SHADE_ROW(f, 7)

/* The macros above spell out 8 light levels and 8 fog levels. */
E_STATIC_ASSERT(E_LIGHT_LEVELS == 8 && E_FOG_LEVELS == 8, stub_lut_matches_levels);

static const e_color stub_shade[E_SHADE_ROWS * E_PALETTE_SIZE] = {
    SHADE_FOG(0) SHADE_FOG(1) SHADE_FOG(2) SHADE_FOG(3)
    SHADE_FOG(4) SHADE_FOG(5) SHADE_FOG(6) SHADE_FOG(7)
};

static const e_palette stub_palettes[1] = {
    { { REP256(BASE_ENTRY, 0, 0) }, stub_shade },
};

/* ------------------------------------------------------------------------- */
/* Materials                                                                 */
/* ------------------------------------------------------------------------- */

#define RGB332(r, g, b) ((uint8_t)(((r) << 5) | ((g) << 2) | (b)))

enum { MAT_GROUND, MAT_CUBE, MAT_WALL, MAT_STAIR, MAT_COUNT };

static const e_material stub_materials[MAT_COUNT] = {
    /* palette, color, texture, flags */
    { 0, RGB332(3, 3, 1), E_NO_TEXTURE, 0 },   /* grey ground */
    { 0, RGB332(7, 0, 0), E_NO_TEXTURE, 0 },   /* red cube */
    { 0, RGB332(6, 5, 2), E_NO_TEXTURE, 0 },   /* beige wall */
    { 0, RGB332(4, 4, 2), E_NO_TEXTURE, 0 },   /* stairs */
};

/* ------------------------------------------------------------------------- */
/* Cube mesh                                                                 */
/* ------------------------------------------------------------------------- */

/* 2 m cube, pivot at the centre of its base. 8.8 metres. */
#define M1 E_VTX_ONE   /* 1 m */
static const e_vtx16 cube_verts[8] = {
    { -M1, 0, -M1 }, { M1, 0, -M1 }, { M1, 0, M1 }, { -M1, 0, M1 },
    { -M1, 2 * M1, -M1 }, { M1, 2 * M1, -M1 }, { M1, 2 * M1, M1 }, { -M1, 2 * M1, M1 },
};

/*
 * Light for the sun direction (3, 12, 4) / 13 and ambient 64:
 * ambient + (255 - ambient) * max(0, n . sun).
 */
#define L_PX 108   /* +X: 64 + 191 * 3 / 13  */
#define L_PY 240   /* +Y: 64 + 191 * 12 / 13 */
#define L_PZ 122   /* +Z: 64 + 191 * 4 / 13  */
#define L_AMB STUB_AMBIENT

static const e_face cube_faces[12] = {
    /* v, material, light, normal, flags (counter-clockwise from outside) */
    { { 4, 7, 6 }, MAT_CUBE, L_PY,  { 0, 127, 0 },  E_FACE_HORIZONTAL }, /* top */
    { { 4, 6, 5 }, MAT_CUBE, L_PY,  { 0, 127, 0 },  E_FACE_HORIZONTAL },
    { { 0, 1, 2 }, MAT_CUBE, L_AMB, { 0, -127, 0 }, E_FACE_HORIZONTAL }, /* bottom */
    { { 0, 2, 3 }, MAT_CUBE, L_AMB, { 0, -127, 0 }, E_FACE_HORIZONTAL },
    { { 1, 5, 6 }, MAT_CUBE, L_PX,  { 127, 0, 0 },  0 },                 /* +X */
    { { 1, 6, 2 }, MAT_CUBE, L_PX,  { 127, 0, 0 },  0 },
    { { 0, 3, 7 }, MAT_CUBE, L_AMB, { -127, 0, 0 }, 0 },                 /* -X */
    { { 0, 7, 4 }, MAT_CUBE, L_AMB, { -127, 0, 0 }, 0 },
    { { 3, 2, 6 }, MAT_CUBE, L_PZ,  { 0, 0, 127 },  0 },                 /* +Z */
    { { 3, 6, 7 }, MAT_CUBE, L_PZ,  { 0, 0, 127 },  0 },
    { { 0, 4, 5 }, MAT_CUBE, L_AMB, { 0, 0, -127 }, 0 },                 /* -Z */
    { { 0, 5, 1 }, MAT_CUBE, L_AMB, { 0, 0, -127 }, 0 },
};

static const e_mesh stub_meshes[1] = {
    {
        cube_verts, cube_faces, NULL,   /* untextured: no UVs */
        8, 12,
        E_FX_FRAC(1733, 1000),          /* sqrt(3) m, rounded up */
        { 0, M1, 0 },                   /* sphere centre */
        { -M1, 0, -M1 },                /* bbox */
        { M1, 2 * M1, M1 },
    },
};

static const e_prefab stub_prefabs[1] = {
    {
        { &stub_meshes[0], NULL },                  /* no box LOD */
        { E_FX(24), E_FX(28), E_DRAW_DISTANCE },
        MAT_CUBE, E_NO_TEXTURE, 0, 0,
    },
};

/* ------------------------------------------------------------------------- */
/* Map: one chunk                                                            */
/* ------------------------------------------------------------------------- */

#define CELL(x, z) ((z) * E_CHUNK_CELLS + (x))
#define WALL       { 12, MAT_WALL, E_CELL_SOLID, 0 }       /* 3 m */
#define STEP(h)    { (h), MAT_STAIR, E_CELL_STAIR, 0 }
#define PLATFORM   { 8, MAT_STAIR, 0, 0 }                  /* 2 m */

/* Unlisted cells are zero: height 0, MAT_GROUND (index 0), no flags. */
static const e_cell stub_cells[E_CHUNK_CELL_COUNT] = {
    /* 3 x 3 solid block */
    [CELL(10, 3)] = WALL, [CELL(11, 3)] = WALL, [CELL(12, 3)] = WALL,
    [CELL(10, 4)] = WALL, [CELL(11, 4)] = WALL, [CELL(12, 4)] = WALL,
    [CELL(10, 5)] = WALL, [CELL(11, 5)] = WALL, [CELL(12, 5)] = WALL,
    /* staircase along +X, 0.5 m per cell, up to a 2 m platform */
    [CELL(3, 10)] = STEP(2), [CELL(4, 10)] = STEP(4),
    [CELL(5, 10)] = STEP(6), [CELL(6, 10)] = STEP(8),
    [CELL(7, 9)] = PLATFORM, [CELL(8, 9)] = PLATFORM,
    [CELL(7, 10)] = PLATFORM, [CELL(8, 10)] = PLATFORM,
    [CELL(7, 11)] = PLATFORM, [CELL(8, 11)] = PLATFORM,
};

static const e_instance stub_instances[2] = {
    /* prefab, x, y, z (8.8 m in the chunk), yaw, flags, pad */
    { 0, 11 * M1, 0, 11 * M1, 0, 0, 0 },
    { 0, 27 * M1, 0, 25 * M1, E_ANGLE_DEG(45), 0, 0 },
};

static const e_chunk stub_chunks[1] = {
    {
        stub_cells, stub_instances, NULL, NULL,
        0,                              /* packed_size */
        2, 0,                           /* ninstances, npvs */
        { 0, 0, 0 },                    /* bbox: whole chunk, up to 3 m */
        { 32 * M1, 3 * M1, 32 * M1 },
        0, { 0, 0, 0 },
    },
};

/* ------------------------------------------------------------------------- */
/* Root                                                                      */
/* ------------------------------------------------------------------------- */

const e_game_data g_game_data = {
    .version = E_ASSETS_VERSION,
    .palettes = stub_palettes,
    .textures = NULL,
    .materials = stub_materials,
    .meshes = stub_meshes,
    .prefabs = stub_prefabs,
    .chunks = stub_chunks,
    .npalettes = 1,
    .ntextures = 0,
    .nmaterials = MAT_COUNT,
    .nmeshes = 1,
    .nprefabs = 1,
    .chunks_w = 1,
    .chunks_h = 1,
    .sky_color = E_RGB(STUB_SKY_R, STUB_SKY_G, STUB_SKY_B),
    .ambient = STUB_AMBIENT,
    .sun_dir = { E_FX_FRAC(3, 13), E_FX_FRAC(12, 13), E_FX_FRAC(4, 13) },
    .spawn_pos = { E_FX(16), 0, E_FX(16) },
    .spawn_yaw = 0,
};
