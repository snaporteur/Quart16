/*
 * e_assets.h - read-only game data formats: the contract with compiler/.
 *
 * Contract header (task T0). The Rust compiler (task T3) emits data.c, a tree of
 * `static const` objects of these types rooted at one e_game_data. The engine
 * reads them in place, from flash; nothing here is ever written at runtime.
 *
 * Any change to a struct, a flag or a constant of this file must be made in the
 * same pull request as the matching compiler change, and must bump
 * E_ASSETS_VERSION. Struct sizes that do not depend on the pointer size are
 * pinned with E_STATIC_ASSERT at the end of the file.
 *
 * ---------------------------------------------------------------------------
 * Conventions
 * ---------------------------------------------------------------------------
 * World axes: right-handed, Y up. X points east, Z points south, so a map seen
 * from above (looking down -Y) has +X to the right and +Z towards the bottom,
 * exactly like the Tiled view: Tiled column -> X, Tiled row -> Z. North is -Z.
 *
 * Units: world positions are metres. In the assets they are stored compactly:
 *   - 8.8 fixed point int16_t (1 unit = 1/256 m, range +-128 m) for mesh
 *     vertices and positions inside a chunk;
 *   - e_fx (16.16) for distances, radii and world positions (e_game_data);
 *   - multiples of E_HEIGHT_STEP (0.25 m) for cell heights.
 *   E_VTX_SHIFT converts: e_fx = (int32_t)v << (E_FX_SHIFT - E_VTX_SHIFT).
 *
 * Rotations: yaw only, as an e_angle around +Y; positive turns
 * counter-clockwise seen from above (+X towards -Z).
 *
 * Winding: a face is front-facing when its vertices are counter-clockwise seen
 * from the outside, in world space (the OBJ / OpenGL convention).
 *
 * Indices: all cross references are indices into the arrays of e_game_data
 * (materials, textures, palettes, prefabs), except mesh pointers inside
 * prefabs and the arrays owned by a mesh or a chunk.
 */
#ifndef E_ASSETS_H
#define E_ASSETS_H

#include "e_types.h"
#include "e_config.h"

/* Version of this format. e_init refuses data with another version. */
#define E_ASSETS_VERSION 1u

/* ------------------------------------------------------------------------- */
/* Geometry                                                                  */
/* ------------------------------------------------------------------------- */

/* Fractional bits of the 8.8 asset coordinates. */
#define E_VTX_SHIFT 8
#define E_VTX_ONE   (1 << E_VTX_SHIFT)   /* 1 m */

/* A mesh vertex in mesh space (or a position inside a chunk): 8.8 metres. */
typedef struct e_vtx16 {
    int16_t x, y, z;
} e_vtx16;

/* Convert one 8.8 coordinate to e_fx. */
#define E_VTX_TO_FX(v) ((e_fx)(v) * (1 << (E_FX_SHIFT - E_VTX_SHIFT)))

/* e_face.flags */
#define E_FACE_HORIZONTAL   0x01u /* the face lies in a horizontal plane (floor,
                                     roof, sidewalk): drawn with the
                                     perspective-correct span rasterizer, whose
                                     texture coordinates come from world X/Z
                                     (the face UVs are ignored) */
#define E_FACE_DOUBLE_SIDED 0x02u /* never backface-culled */

/*
 * A triangle of a mesh. 12 bytes.
 * `light` is the precomputed diffuse + ambient light of the face for the
 * unrotated mesh and the game's sun direction, 0 (darkest) to 255 (full).
 * It is exact for instances whose yaw is 0. For rotated instances the engine
 * may recompute it from the normal `n` (or ignore the error: the compiler
 * computes it, so it already includes any baked ambient term).
 * The light level used by the LUT is light >> (8 - E_LIGHT_LEVELS_LOG2).
 */
typedef struct e_face {
    uint16_t v[3];      /* vertex indices into e_mesh.verts, counter-clockwise */
    uint8_t  material;  /* index into e_game_data.materials */
    uint8_t  light;     /* precomputed light, 0-255 */
    int8_t   n[3];      /* unit face normal in mesh space, * 127 */
    uint8_t  flags;     /* E_FACE_* */
} e_face;

/* Texture coordinates of one face vertex, in texels, fixed point with
 * E_UV_SHIFT fractional bits (12.4: +-2048 texels, 1/16 texel precision).
 * Textures repeat: the rasterizer wraps them with the size masks. */
#define E_UV_SHIFT 4
typedef struct e_uv {
    int16_t u, v;
} e_uv;

/*
 * A mesh: an indexed triangle list in mesh space. The mesh origin is the
 * pivot an instance is placed and rotated around (the compiler puts it at the
 * bottom centre of the model).
 */
typedef struct e_mesh {
    const e_vtx16 *verts;   /* nverts vertices */
    const e_face  *faces;   /* nfaces faces */
    const e_uv    *uvs;     /* 3 * nfaces entries (face i uses uvs[3i..3i+2],
                               in the order of e_face.v), or NULL when no face
                               of the mesh uses a textured material */
    uint16_t nverts;        /* <= E_MESH_MAX_VERTS */
    uint16_t nfaces;        /* <= E_MESH_MAX_FACES */
    e_fx     radius;        /* bounding sphere radius around `center`, metres */
    e_vtx16  center;        /* bounding sphere centre, mesh space; rotate it
                               with the instance */
    e_vtx16  bbox_min;      /* axis-aligned bounding box, mesh space */
    e_vtx16  bbox_max;
} e_mesh;

/* ------------------------------------------------------------------------- */
/* Colours, palettes, lighting and fog                                       */
/* ------------------------------------------------------------------------- */

/*
 * Light and fog are applied with a lookup table per palette. For every light
 * level l, fog level f and palette index i, the table gives the final RGB565
 * colour:
 *     shade[((f << E_LIGHT_LEVELS_LOG2) + l) * 256 + i]
 * Light level 0 is the darkest (ambient only), E_LIGHT_LEVELS - 1 is full
 * light. Fog level 0 is no fog, E_FOG_LEVELS - 1 is the sky colour of
 * e_game_data (fog level f blends towards it by f / (E_FOG_LEVELS - 1)).
 * Size: E_FOG_LEVELS * E_LIGHT_LEVELS * 256 * 2 B = 32 KB of flash per palette.
 * A rasterizer picks one 256-entry row per face (or per span) with
 * e_palette_row() and then maps texel indices through it.
 */
#define E_LIGHT_LEVELS_LOG2 3
#define E_LIGHT_LEVELS      (1 << E_LIGHT_LEVELS_LOG2)   /* 8 */
#define E_FOG_LEVELS_LOG2   3
#define E_FOG_LEVELS        (1 << E_FOG_LEVELS_LOG2)     /* 8 */
#define E_PALETTE_SIZE      256
#define E_SHADE_ROWS        (E_LIGHT_LEVELS * E_FOG_LEVELS)

typedef struct e_palette {
    e_color        colors[E_PALETTE_SIZE]; /* base colours: full light, no fog */
    const e_color *shade;                  /* E_SHADE_ROWS * E_PALETTE_SIZE
                                              entries, layout above */
} e_palette;

/* The 256-entry LUT row of a palette for one fog level and one light level. */
static E_INLINE const e_color *e_palette_row(const e_palette *pal, unsigned fog,
                                             unsigned light)
{
    E_ASSERT(fog < E_FOG_LEVELS && light < E_LIGHT_LEVELS);
    return pal->shade + ((((size_t)fog << E_LIGHT_LEVELS_LOG2) + light) << 8);
}

/* e_texture.flags */
#define E_TEX_TRANSPARENT 0x01u   /* texel index 0 is transparent (not drawn) */

/*
 * A palettised texture: one byte per texel, an index into one palette.
 * Sizes are powers of two, so texel (u, v) is
 *     texels[((v & (h - 1)) << log2w) | (u & (w - 1))]
 * with w = 1 << log2w and h = 1 << log2h; rows are stored top to bottom.
 */
typedef struct e_texture {
    const uint8_t *texels;  /* w * h indices, row-major */
    uint8_t log2w;          /* <= E_TEXTURE_MAX_LOG2 */
    uint8_t log2h;          /* <= E_TEXTURE_MAX_LOG2 */
    uint8_t palette;        /* index into e_game_data.palettes */
    uint8_t flags;          /* E_TEX_* */
} e_texture;

/* e_material.texture when the material is a flat colour. */
#define E_NO_TEXTURE 0xFFu

/* e_material.flags */
#define E_MAT_UNLIT 0x01u   /* ignore the face light: always full light */
#define E_MAT_NO_FOG 0x02u  /* ignore fog (e.g. lit signs) */

/*
 * A surface material. 4 bytes. Either a flat colour or a texture:
 *   - flat: texture == E_NO_TEXTURE, the face is filled with `color`;
 *   - textured: texture is an index into e_game_data.textures, whose palette
 *     must be `palette`; `color` is then the average colour of the texture,
 *     used for far LODs and impostors.
 */
typedef struct e_material {
    uint8_t palette;   /* index into e_game_data.palettes */
    uint8_t color;     /* index into that palette */
    uint8_t texture;   /* index into e_game_data.textures, or E_NO_TEXTURE */
    uint8_t flags;     /* E_MAT_* */
} e_material;

/* ------------------------------------------------------------------------- */
/* Prefabs and instances                                                     */
/* ------------------------------------------------------------------------- */

/* Levels of detail of a prefab, nearest first. */
enum {
    E_LOD_FULL = 0,     /* the full mesh */
    E_LOD_BOX = 1,      /* a simplified mesh (usually its bounding box) */
    E_LOD_IMPOSTOR = 2, /* a flat-coloured quad or box with the extents of the
                           full mesh, in impostor_material */
    E_LOD_COUNT = 3
};

/* Number of LOD levels that are meshes (E_LOD_FULL and E_LOD_BOX). */
#define E_LOD_MESHES 2

/*
 * A placeable model with its levels of detail. At distance d from the camera
 * the engine uses the first level L with d < lod_dist[L] whose mesh exists
 * (mesh[E_LOD_BOX] may be NULL, and then the box level is skipped). Beyond
 * lod_dist[E_LOD_IMPOSTOR] the instance is not drawn. Distances increase and
 * the last one is at most E_DRAW_DISTANCE.
 */
typedef struct e_prefab {
    const e_mesh *mesh[E_LOD_MESHES]; /* [E_LOD_FULL] never NULL */
    e_fx    lod_dist[E_LOD_COUNT];    /* max distance of each level, metres */
    uint8_t impostor_material;        /* index into e_game_data.materials */
    uint8_t impostor_texture;         /* reserved: E_NO_TEXTURE in version 1 */
    uint8_t flags;                    /* reserved, 0 */
    uint8_t pad;
} e_prefab;

/*
 * One placed prefab. 12 bytes. The position is relative to the origin of the
 * chunk that holds the instance (its minimum X/Z corner, at Y = 0), in 8.8
 * metres; an instance belongs to the chunk that contains its position, and the
 * chunk bounding box includes the instance's bounding sphere.
 * Collisions never come from instances: they use the cell grid only.
 */
typedef struct e_instance {
    uint16_t prefab;    /* index into e_game_data.prefabs */
    int16_t  x, y, z;   /* pivot position in the chunk, 8.8 metres */
    e_angle  yaw;       /* rotation around +Y; multiples of E_ANGLE_QUARTER are
                           the common, cheapest case */
    uint8_t  flags;     /* reserved, 0 */
    uint8_t  pad;
} e_instance;

/* ------------------------------------------------------------------------- */
/* Cells and chunks                                                          */
/* ------------------------------------------------------------------------- */

/* e_cell.flags */
#define E_CELL_SOLID    0x01u /* impassable column from the ground up to `height`
                                 (walls, building footprints); it blocks the
                                 player and the camera ray */
#define E_CELL_STAIR    0x02u /* part of a staircase or ramp: the walkable height
                                 is interpolated with the neighbours for smooth
                                 movement; a ramp mesh instance draws it */
#define E_CELL_NO_FLOOR 0x04u /* the grid does not draw this cell's top: an
                                 instance mesh covers it (buildings, ramps) */
#define E_CELL_WATER    0x08u /* reserved for later (not walkable, no floor) */

/*
 * One 2 m x 2 m grid cell. 4 bytes.
 * `height` is the top of the cell in E_HEIGHT_STEP units (0.25 m): the floor
 * the player stands on, or the top of a solid column. `ground` is the material
 * of the cell's top surface, which the renderer draws as a horizontal face at
 * that height (unless E_CELL_NO_FLOOR); the vertical sides between cells of
 * different heights use the same material.
 */
typedef struct e_cell {
    uint8_t height;   /* top, in E_HEIGHT_STEP units */
    uint8_t ground;   /* index into e_game_data.materials */
    uint8_t flags;    /* E_CELL_* */
    uint8_t pad;      /* 0 */
} e_cell;

/* Number of cells in a chunk. */
#define E_CHUNK_CELL_COUNT (E_CHUNK_CELLS * E_CHUNK_CELLS)

/* e_chunk.flags */
#define E_CHUNK_COMPRESSED 0x01u /* cells and instances are in `packed`
                                    (reserved: version 1 never compresses) */

/*
 * A 16 x 16 cell piece of the map. Chunk (cx, cz) covers world X in
 * [cx * E_CHUNK_SIZE, (cx + 1) * E_CHUNK_SIZE) and the same for Z.
 * Cell (x, z) of the chunk (x along +X, z along +Z, both 0-15) is
 * cells[z * E_CHUNK_CELLS + x].
 */
typedef struct e_chunk {
    const e_cell     *cells;      /* E_CHUNK_CELL_COUNT cells, or NULL when
                                     compressed */
    const e_instance *instances;  /* ninstances instances (NULL if none) */
    const uint8_t    *packed;     /* compressed payload, or NULL */
    const uint16_t   *pvs;        /* reserved for T9: indices of the chunks
                                     potentially visible from this one
                                     (into e_game_data.chunks); NULL = no PVS */
    uint32_t packed_size;         /* bytes of `packed`, 0 when uncompressed */
    uint16_t ninstances;
    uint16_t npvs;                /* entries of `pvs` */
    e_vtx16  bbox_min;            /* bounding box of the cells and the
                                     instances, chunk space, 8.8 metres */
    e_vtx16  bbox_max;
    uint8_t  flags;               /* E_CHUNK_* */
    uint8_t  pad[3];
} e_chunk;

/* ------------------------------------------------------------------------- */
/* The whole game                                                            */
/* ------------------------------------------------------------------------- */

/*
 * Root of the game data (data.h declares the instance, g_game_data).
 * The map is chunks_w x chunks_h chunks, row-major:
 *     chunk (cx, cz) = chunks[cz * chunks_w + cx]
 * so the world spans X in [0, chunks_w * E_CHUNK_SIZE) and Z likewise.
 */
typedef struct e_game_data {
    uint32_t version;              /* E_ASSETS_VERSION */

    const e_palette  *palettes;    /* npalettes palettes, at least one */
    const e_texture  *textures;    /* ntextures (may be 0) */
    const e_material *materials;   /* nmaterials, at least one, <= 256 */
    const e_mesh     *meshes;      /* every mesh, for tools and tests */
    const e_prefab   *prefabs;     /* nprefabs */
    const e_chunk    *chunks;      /* chunks_w * chunks_h */

    uint16_t npalettes;
    uint16_t ntextures;            /* <= 255 (E_NO_TEXTURE is reserved) */
    uint16_t nmaterials;
    uint16_t nmeshes;
    uint16_t nprefabs;
    uint16_t chunks_w;             /* map width in chunks (along X) */
    uint16_t chunks_h;             /* map height in chunks (along Z) */

    e_color  sky_color;            /* clear colour, and the colour of full fog */
    uint8_t  ambient;              /* light of a face facing away from the sun,
                                      0-255, used when relighting rotated faces */
    uint8_t  pad;

    e_fx     sun_dir[3];           /* unit vector pointing towards the sun,
                                      world space (x, y, z) */
    e_fx     spawn_pos[3];         /* player spawn, world metres (x, y, z) */
    e_angle  spawn_yaw;            /* player spawn heading */
    uint16_t pad2;
} e_game_data;

/* ------------------------------------------------------------------------- */
/* Layout checks                                                             */
/* ------------------------------------------------------------------------- */

E_STATIC_ASSERT(sizeof(e_vtx16) == 6, e_vtx16_is_6_bytes);
E_STATIC_ASSERT(sizeof(e_face) == 12, e_face_is_12_bytes);
E_STATIC_ASSERT(sizeof(e_uv) == 4, e_uv_is_4_bytes);
E_STATIC_ASSERT(sizeof(e_material) == 4, e_material_is_4_bytes);
E_STATIC_ASSERT(sizeof(e_instance) == 12, e_instance_is_12_bytes);
E_STATIC_ASSERT(sizeof(e_cell) == 4, e_cell_is_4_bytes);
E_STATIC_ASSERT(E_CHUNK_CELL_COUNT == 256, chunk_has_256_cells);
E_STATIC_ASSERT(E_LIGHT_LEVELS_LOG2 <= 8 && E_FOG_LEVELS_LOG2 <= 8,
                light_and_fog_levels_fit_in_a_byte);
E_STATIC_ASSERT(E_TEXTURE_MAX_LOG2 <= 8, texture_coordinates_fit);

#endif /* E_ASSETS_H */
