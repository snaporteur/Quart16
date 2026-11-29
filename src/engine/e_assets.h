/*
 * e_assets.h - read-only game data formats: the contract with workflow/compiler/.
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
 * like the scene arrays (docs/formats.md): column -> X, row -> Z. North is -Z.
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

/* Version of this format. e_init refuses data with another version.
 * 3: the road graph (e_road_node, e_road_lane, e_road_graph, e_game_data.roads). */
#define E_ASSETS_VERSION 13u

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
 * level l, fog level f and palette index i, the final RGB565 colour is
 *     e_palette_row(pal, f, l)[i]
 * Light level 0 is the darkest (ambient only), E_LIGHT_LEVELS - 1 is full
 * light. Fog level 0 is no fog, E_FOG_LEVELS - 1 is the sky colour of
 * e_game_data (fog level f blends towards it by f / (E_FOG_LEVELS - 1)).
 *
 * The table is packed (version 2): a row only holds the `ncolors` entries the
 * game uses (every texel and material colour index is below ncolors), and
 * `rows` gives, for each of the E_SHADE_ROWS (fog, light) pairs, the offset of
 * its row in `shade`, so identical rows (all the light levels of the last fog
 * level are the sky colour) are stored once. Flash: about
 * E_SHADE_ROWS * ncolors * 2 B plus E_SHADE_ROWS * 2 B of offsets.
 * A rasterizer picks one row per face (or per span) with e_palette_row() and
 * then maps texel indices through it; the row pointer is all e_raster sees.
 */
#define E_LIGHT_LEVELS_LOG2 3
#define E_LIGHT_LEVELS      (1 << E_LIGHT_LEVELS_LOG2)   /* 8 */
#define E_FOG_LEVELS_LOG2   4
#define E_FOG_LEVELS        (1 << E_FOG_LEVELS_LOG2)     /* 16 */
#define E_PALETTE_SIZE      256
#define E_SHADE_ROWS        (E_LIGHT_LEVELS * E_FOG_LEVELS)

typedef struct e_palette {
    e_color         colors[E_PALETTE_SIZE]; /* base colours: full light, no fog */
    const e_color  *shade;                  /* packed rows of ncolors entries */
    const uint16_t *rows;                   /* E_SHADE_ROWS offsets into shade,
                                               index (fog << E_LIGHT_LEVELS_LOG2)
                                               + light */
    uint16_t        ncolors;                /* entries per row, 1-256 */
    uint16_t        pad;
} e_palette;

/* The LUT row of a palette for one fog level and one light level: valid for
 * the indices below pal->ncolors. */
static E_INLINE const e_color *e_palette_row(const e_palette *pal, unsigned fog,
                                             unsigned light)
{
    E_ASSERT(fog < E_FOG_LEVELS && light < E_LIGHT_LEVELS);
    return pal->shade + pal->rows[(fog << E_LIGHT_LEVELS_LOG2) + light];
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
    E_LOD_IMPOSTOR = 2, /* the prefab's sprite impostor (e_impostor), or a
                           flat-coloured box with the extents of the full mesh,
                           in impostor_material */
    E_LOD_COUNT = 3
};

/* Number of LOD levels that are meshes (E_LOD_FULL and E_LOD_BOX). */
#define E_LOD_MESHES 2

/*
 * A placeable model with its levels of detail. The engine measures an instance
 * by its LOD depth d: the smallest view depth of the full mesh's bounding box
 * (as placed), raised for map instances to E_FRUSTUM_CORNER_DEN /
 * E_FRUSTUM_CORNER_NUM (9/11) of the camera's horizontal Chebyshev distance to
 * the instance's chunk (a lower bound of the depth of any on-screen point of
 * that chunk, which reaches the draw distance when the chunk leaves the active
 * window). It uses the first level L with
 * d < lod_dist[L] whose mesh exists (mesh[E_LOD_BOX] may be NULL, and then the
 * box level is skipped). At the impostor level a prefab with an `impostor` is
 * drawn as its sprite, unless it is tilted (pitch or roll: sprites stand
 * upright), and else as the box. Beyond lod_dist[E_LOD_IMPOSTOR] the instance
 * is not drawn. The same d gives the instance its fog level, so with
 * lod_dist[E_LOD_IMPOSTOR] == E_DRAW_DISTANCE an instance only disappears once
 * it is in full fog (no pop-in). Distances increase and the last one is at most
 * E_DRAW_DISTANCE.
 */
/* ------------------------------------------------------------------------- */
/* Sprite impostors (version 10; for any prefab since version 11)            */
/* ------------------------------------------------------------------------- */

/* A frame of an impostor: the pose of animation `anim` at `t` ms. */
typedef struct e_impostor_frame {
    uint16_t t;        /* milliseconds into the animation */
    uint8_t  anim;     /* index into the prefab character's anims, 255: the
                          rest pose (the only one of a prefab without a
                          character) */
    uint8_t  pad;
} e_impostor_frame;

/* e_impostor.flags */
#define E_IMPOSTOR_MIRROR 0x01u /* only directions 0..ndirs/2 are stored; the
                                   others are their mirror images */

/*
 * The sprites of a prefab seen from afar: the compiler renders it from `ndirs`
 * directions around it (direction d: the camera at d * 360 / ndirs degrees
 * counter-clockwise from its front, seen from above) for each frame, into one
 * atlas texture. Sprite (frame f, stored direction s) is atlas cell
 * f * nstored + s, cell c at column c % cols and row c / cols, sprite_w x
 * sprite_h texels; texel row 0 is the top. At the impostor level the engine
 * draws the sprite as an upright quad facing the camera, `width` metres wide
 * centred on the prefab's origin and from `bottom` to `bottom + height` metres
 * above it, in `material` (textured with the atlas, unlit, colour key 0).
 * 24 bytes on 32-bit targets.
 */
typedef struct e_impostor {
    const e_impostor_frame *frames; /* nframes, sorted by anim then t */
    e_fx     width, height, bottom;
    uint8_t  material;
    uint8_t  ndirs;                 /* 4, 8 or 16 */
    uint8_t  nframes;
    uint8_t  flags;                 /* E_IMPOSTOR_* */
    uint8_t  sprite_w, sprite_h;    /* texels */
    uint8_t  cols;                  /* sprites per atlas row */
    uint8_t  pad;
} e_impostor;

/* ------------------------------------------------------------------------- */
/* Limbed characters (version 9)                                             */
/* ------------------------------------------------------------------------- */

/* No parent: the part that hangs from the character's origin. */
#define E_PART_ROOT 0xFFu

/*
 * A rigid part of a character (docs/formats.md 5.5). Its mesh is in its own
 * space: the joint (the point it turns around) is the mesh origin. 12 bytes
 * on 32-bit targets.
 */
typedef struct e_part {
    const e_mesh *mesh;
    e_vtx16  joint;     /* the joint, 8.8 metres from the parent's joint (from
                           the character's origin for the root) at rest */
    uint8_t  parent;    /* index of the parent part (lower than this one), or
                           E_PART_ROOT */
    uint8_t  pad;
} e_part;

/*
 * An animation: nkeys poses at times[k] (milliseconds, increasing, from 0),
 * each giving every part's [pitch, yaw, roll] around its joint
 * (angles[(k * nparts + part) * 3 + axis], R = Ry(yaw) Rx(pitch) Rz(roll),
 * like e_draw_prefab_rot). Between two keys the angles are interpolated the
 * short way round; a looping animation goes back to its first key after
 * `duration`.
 */
typedef struct e_animation {
    const char     *name;      /* "walk", ...: e_character_anim finds it */
    const uint16_t *times;     /* nkeys, milliseconds */
    const e_angle  *angles;    /* nkeys * nparts * 3 */
    e_fx     duration;         /* seconds */
    uint16_t nkeys;            /* >= 1 */
    uint8_t  loop;             /* 1: loops, 0: holds its last pose */
    uint8_t  pad;
} e_animation;

/* The skeleton and the animations of a character prefab. */
typedef struct e_character {
    const e_part      *parts;  /* nparts, parents first */
    const e_animation *anims;  /* nanims */
    uint8_t  nparts;
    uint8_t  nanims;
    uint16_t pad;
} e_character;

typedef struct e_prefab {
    const e_mesh *mesh[E_LOD_MESHES]; /* [E_LOD_FULL] never NULL; for a
                                         character, all its parts at rest */
    e_fx    lod_dist[E_LOD_COUNT];    /* max distance of each level, metres */
    uint8_t impostor_material;        /* index into e_game_data.materials */
    uint8_t impostor_texture;         /* reserved: E_NO_TEXTURE in version 1 */
    uint8_t flags;                    /* reserved, 0 */
    uint8_t pad;
    const e_character *character;     /* limbed character (version 9), or
                                         NULL; its parts are posed at the full
                                         level (e_draw_prefab_anim) */
    const e_impostor *impostor;       /* sprites for the impostor level
                                         (version 11), or NULL: a box */
} e_prefab;

/*
 * One placed prefab. 16 bytes. The position is relative to the origin of the
 * chunk that holds the instance (its minimum X/Z corner, at Y = 0), in 8.8
 * metres; an instance belongs to the chunk that contains its position, and the
 * chunk bounding box includes the instance's bounding sphere.
 * An instance's collisions and zones are its object's volumes, placed in the
 * world by the compiler (e_volume, version 6). Instances are numbered in the
 * order of e_game_data.instances: chunk after chunk, in each chunk's order.
 */
typedef struct e_instance {
    uint16_t prefab;    /* index into e_game_data.prefabs */
    int16_t  x, y, z;   /* pivot position in the chunk, 8.8 metres */
    e_angle  yaw;       /* rotation around +Y; multiples of E_ANGLE_QUARTER are
                           the common, cheapest case */
    e_angle  pitch;     /* tilt (version 8): R = Ry(yaw) Rx(pitch) Rz(roll), as */
    e_angle  roll;      /* e_draw_prefab_rot; 0 and 0 for an upright object */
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
                              /* 0x02: reserved (E_CELL_STAIR until version 4;
                                 stairs are now sloped cells) */
#define E_CELL_NO_FLOOR 0x04u /* the grid does not draw this cell's top: an
                                 instance mesh covers it (buildings, ramps) */
#define E_CELL_WATER    0x08u /* reserved for later (not walkable, no floor) */
#define E_CELL_SLOPED   0x10u /* the corners differ (version 5): `slope` indexes
                                 the chunk's e_slope table */
#define E_CELL_STEEP    0x20u /* a triangle of the slope rises more than 45
                                 degrees: a wall for movement (e_world.h); only
                                 with E_CELL_SLOPED */

/*
 * One 2 m x 2 m grid cell. 4 bytes.
 * `height` is the top of the cell in E_HEIGHT_STEP units (0.25 m): the floor
 * the player stands on, or the top of a solid column. `ground` is the material
 * of the cell's top surface, which the renderer draws as a horizontal face at
 * that height (unless E_CELL_NO_FLOOR); the vertical sides between cells of
 * different heights use the same material.
 *
 * A sloped cell (E_CELL_SLOPED, version 5) has four corner heights, stored in
 * chunk->slopes[slope]; its `height` is the highest corner (what the raycast,
 * the PVS and the bounding boxes use). Its surface is two triangles split
 * along the north-west / south-east diagonal; with u east and v south in
 * [0, 1] across the cell:
 *   u >= v: h = nw + (ne - nw) u + (se - ne) v   (triangle NW, NE, SE)
 *   u <  v: h = nw + (se - sw) u + (sw - nw) v   (triangle NW, SE, SW)
 */
typedef struct e_cell {
    uint8_t height;   /* top, in E_HEIGHT_STEP units */
    uint8_t ground;   /* index into e_game_data.materials */
    uint8_t flags;    /* E_CELL_* */
    uint8_t slope;    /* index into the chunk's slopes when E_CELL_SLOPED,
                         else 0 */
} e_cell;

/* Indices of e_slope.h. */
enum { E_SLOPE_NW = 0, E_SLOPE_NE = 1, E_SLOPE_SW = 2, E_SLOPE_SE = 3 };

/*
 * The corners of a sloped cell (version 5). 6 bytes. Heights in E_HEIGHT_STEP
 * units, at least one of them differs from the others. light[] is the
 * precomputed face light (0-255, as e_face.light) of the two triangles:
 * [0] NW-NE-SE, [1] NW-SE-SW.
 */
typedef struct e_slope {
    uint8_t h[4];     /* E_SLOPE_NW, NE, SW, SE */
    uint8_t light[2];
} e_slope;

/* Number of cells in a chunk. */
#define E_CHUNK_CELL_COUNT (E_CHUNK_CELLS * E_CHUNK_CELLS)

/* e_chunk.flags */
#define E_CHUNK_COMPRESSED 0x01u /* cells and instances are in `packed`
                                    (reserved: never emitted, see e_world.h) */

/*
 * Potentially visible sets (PVS). chunk->pvs holds E_PVS_MASKS masks, laid out
 * [eye level][region z][region x] (e_config.h: E_PVS_LEVELS levels,
 * E_PVS_REGIONS_SIDE^2 eye regions of E_PVS_REGION_CELLS^2 cells). The mask of
 * a region and a level has bit (dz + 1) * E_ACTIVE_CHUNKS_SIDE + (dx + 1) set
 * when the chunk (cx + dx, cz + dz) of the active window may show at least one
 * pixel to a camera inside that region, at a height up to the level's
 * (E_PVS_EYE_LOW, E_PVS_EYE_MAX), within the draw distance; the chunk's own bit
 * is always set. While the camera is inside the map and not above
 * E_PVS_EYE_MAX, the engine draws only the active chunks of the mask of the
 * camera's region at the lowest level that covers its height. pvs == NULL
 * (npvs == 0) means "everything is potentially visible".
 * The compiler's algorithm is described in workflow/compiler/src/pvs.rs. It assumes
 * that SOLID cells are opaque up to their top (the meshes that draw them fill
 * their footprint) and that the camera is never inside a SOLID column.
 */

/* ------------------------------------------------------------------------- */
/* Volumes, zones and props (version 6)                                      */
/* ------------------------------------------------------------------------- */

/* A point of a volume's base, world metres. */
typedef struct e_vxz {
    e_fx x, z;
} e_vxz;

/* A plane over the base of a volume: h(x, z) = h0 + gx (x - p0.x) +
 * gz (z - p0.z), with p0 the volume's first point; metres, gx and gz in
 * metres per metre (0 for a flat cap). */
typedef struct e_vplane {
    e_fx h0, gx, gz;
} e_vplane;

/* e_volume.flags */
#define E_VOL_BLOCKS 0x01u /* a solid or collision volume: blocks movement and
                              the ray */
#define E_VOL_ZONE   0x02u /* a zone: found by e_world_zones_at, never blocks */

/* Most points of a volume's base. */
#define E_VOLUME_MAX_POINTS 8

/*
 * A volume of a placed object, in the world (docs/formats.md §5.1): a prism
 * whose base is a convex polygon seen from above, between the bottom and top
 * planes (bottom <= top over the whole base). 36 bytes on 32-bit targets.
 * The points go counter-clockwise seen from above: for each edge a -> b, a
 * point p is inside when (b.x - a.x)(p.z - a.z) - (b.z - a.z)(p.x - a.x) <= 0.
 * Drawn volumes (role solid and detail) are also part of their object's mesh:
 * the engine only uses these for collisions, the ray and the zones.
 */
typedef struct e_volume {
    const e_vxz *pts;      /* npts points (3 to E_VOLUME_MAX_POINTS) */
    e_vplane bottom, top;
    uint16_t instance;     /* index into e_game_data.instances */
    uint8_t  npts;
    uint8_t  flags;        /* E_VOL_* */
    uint8_t  tag;          /* zones: DATA_TAG_<TAG> in data.h, else 0 */
    uint8_t  pad[3];
} e_volume;

/* A volume overlapping a chunk, with the cells of the chunk its base's
 * bounding box covers (local cell coordinates 0-15, inclusive). 6 bytes. */
typedef struct e_volref {
    uint16_t volume;       /* index into e_game_data.volumes */
    uint8_t  x0, z0, x1, z1;
} e_volref;

/* An integer property of an instance (the scene's `props`). Sorted by
 * instance, then key. 8 bytes. */
typedef struct e_prop {
    uint16_t instance;     /* index into e_game_data.instances */
    uint8_t  key;          /* DATA_PROP_<KEY> in data.h */
    uint8_t  pad;
    int32_t  value;
} e_prop;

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
    const uint16_t   *pvs;        /* E_PVS_MASKS visibility masks (above), or
                                     NULL: no PVS, draw every active chunk */
    const e_slope    *slopes;     /* nslopes corner sets of the sloped cells
                                     (version 5), or NULL */
    const e_volref   *vols;       /* nvols volumes that overlap the chunk
                                     (version 6), or NULL */
    uint32_t packed_size;         /* bytes of `packed`, 0 when uncompressed */
    uint16_t ninstances;
    uint16_t npvs;                /* entries of `pvs`: E_PVS_MASKS or 0 */
    e_vtx16  bbox_min;            /* bounding box of the cells and the
                                     instances, chunk space, 8.8 metres */
    e_vtx16  bbox_max;
    uint8_t  flags;               /* E_CHUNK_* */
    uint8_t  pad;
    uint16_t nslopes;             /* at most 256 (e_cell.slope is a byte) */
    uint16_t nvols;
    uint16_t pad2;
} e_chunk;

/* ------------------------------------------------------------------------- */
/* Road graph (version 3)                                                    */
/* ------------------------------------------------------------------------- */

/*
 * The road network the traffic AI drives on, derived by the compiler
 * (workflow/compiler/src/roads.rs) from the cells whose ground is the
 * manifest's ground named "road". Read in place from flash through
 * e_roads.h; the engine itself never uses it.
 *
 * Model (orthogonal street grid):
 *   - a node is a junction (a rectangle of road cells where roads cross, meet
 *     in a T or turn a corner) or a dead end (the last road-width square of a
 *     road that stops at the map edge or at a non-road cell);
 *   - a road segment joins two nodes; it has one lane per direction, with
 *     right-hand traffic: a lane runs along the segment, a quarter of the road
 *     width to the right of the centre line for its direction of travel
 *     (driving east, +X, the lane is on the south, +Z, side);
 *   - a lane starts where its segment leaves its start node (on the edge of a
 *     junction rectangle, or at the centre of a dead end) and ends where it
 *     enters its end node. Inside a node, the straight line from the end of a
 *     lane to the start of any lane leaving that node stays on road cells (the
 *     node area is a rectangle of road): that is how a car crosses a junction
 *     or makes a U-turn;
 *   - lanes are straight. In version 3 they are also axis-aligned (heading a
 *     multiple of E_ANGLE_QUARTER), but code should not rely on that.
 *
 * Units: positions are unsigned, in E_ROAD_POS units of 1/16 m (0 to
 * 4096 m), world X / Z like everything else; directions are unit vectors in
 * Q14 (E_ROAD_DIR_ONE = 1.0); headings are e_angles like instance yaws (0
 * faces -Z, counter-clockwise seen from above, so the forward vector of
 * heading h is (-sin h, -cos h)).
 *
 * Layout: nodes are sorted by (z, x) and lanes by (start node, heading), so
 * the lanes leaving node n are lanes[n.first_lane .. n.first_lane + n.nout),
 * by increasing heading. Every lane has a reverse (the same segment driven the
 * other way), every node has at least one outgoing lane, and a node with a
 * single one (its only road's reverse) is flagged E_ROAD_NODE_DEAD_END: the
 * U-turn is the way out.
 * Flash: 12 B per node + 24 B per lane + 12 B (about 4 KB for the city).
 */
#define E_ROAD_POS_SHIFT 4                       /* 1/16 m */
#define E_ROAD_POS_ONE   (1 << E_ROAD_POS_SHIFT) /* 1 m */
#define E_ROAD_DIR_SHIFT 14
#define E_ROAD_DIR_ONE   (1 << E_ROAD_DIR_SHIFT) /* 1.0 in Q14 */

/* Longest lane the compiler emits, in metres. It bounds the integer
 * arithmetic of e_roads.c (no 32-bit overflow). */
#define E_ROAD_MAX_LANE_M 1024

/* Convert a road position to e_fx metres. */
#define E_ROAD_POS_TO_FX(v) ((e_fx)(v) * (1 << (E_FX_SHIFT - E_ROAD_POS_SHIFT)))
/* Convert a Q14 lane direction component to e_fx. */
#define E_ROAD_DIR_TO_FX(v) ((e_fx)(v) * (1 << (E_FX_SHIFT - E_ROAD_DIR_SHIFT)))

/* e_road_node.flags */
#define E_ROAD_NODE_DEAD_END 0x01u /* a single lane leaves the node: the
                                      reverse of the only lane arriving, i.e.
                                      the U-turn */
#define E_ROAD_NODE_JUNCTION 0x02u /* the node is a junction rectangle of road
                                      cells (crossing, T or corner); without
                                      it, the node is the U-turn square at the
                                      end of a road */

/*
 * A node of the road graph. 12 bytes.
 * The node area, the rectangle [x - hx, x + hx] x [z - hz, z + hz], is made of
 * road cells only: a car may drive anywhere inside it.
 */
typedef struct e_road_node {
    uint16_t x, z;        /* centre of the node area, E_ROAD_POS units */
    uint16_t hx, hz;      /* half extents of the node area, E_ROAD_POS */
    uint16_t first_lane;  /* first outgoing lane (index into lanes) */
    uint8_t  nout;        /* number of outgoing lanes, >= 1 */
    uint8_t  flags;       /* E_ROAD_NODE_* */
} e_road_node;

/*
 * One lane: a straight, one-way stretch of a road segment from node `from` to
 * node `to`. 24 bytes.
 * The point at distance s (0 <= s <= length) along the lane is
 *     (x0, z0) + s * (dx, dz)
 * and (x1, z1) is the point at s = length. A car driving it faces `heading`.
 * The lane is `width` wide (half the road), centred on that line, and lies on
 * road cells entirely.
 */
typedef struct e_road_lane {
    uint16_t x0, z0;      /* start point, E_ROAD_POS units */
    uint16_t x1, z1;      /* end point, E_ROAD_POS units */
    uint16_t length;      /* E_ROAD_POS units, <= E_ROAD_MAX_LANE_M m */
    e_angle  heading;     /* direction of travel as a yaw */
    int16_t  dx, dz;      /* unit direction of travel, Q14 (E_ROAD_DIR_ONE) */
    uint16_t from, to;    /* start and end nodes (indices into nodes) */
    uint16_t reverse;     /* the lane of the same segment, the other way */
    uint8_t  width;       /* lane width, E_ROAD_POS units (half the road) */
    uint8_t  flags;       /* reserved, 0 */
} e_road_lane;

/* The road graph of a map (e_game_data.roads). */
typedef struct e_road_graph {
    const e_road_node *nodes;   /* nnodes nodes */
    const e_road_lane *lanes;   /* nlanes lanes */
    uint16_t nnodes;
    uint16_t nlanes;
} e_road_graph;

/* ------------------------------------------------------------------------- */
/* Text                                                                      */
/* ------------------------------------------------------------------------- */

/*
 * The bitmap font (version 12): `nglyphs` glyphs of w x h pixels, one bit per
 * pixel. 12 bytes on the devices.
 */
typedef struct e_font {
    const uint16_t *codes;  /* code point of each glyph, ascending */
    const uint8_t  *rows;   /* nglyphs * h bytes, top row first; bit 7 is the
                               leftmost pixel */
    uint16_t nglyphs;       /* 1 to 256 */
    uint8_t  w;             /* 1 to 8: also the advance between characters */
    uint8_t  h;             /* 1 to 16 */
} e_font;

/* ------------------------------------------------------------------------- */
/* Cutscenes (version 13)                                                    */
/* ------------------------------------------------------------------------- */

/*
 * A cutscene: a camera track, actors moved along their own tracks, events for
 * the game and subtitles, over one clock in seconds. The compiler makes them
 * from assets/cutscenes/ (docs/formats.md section 6); they can also be written
 * by hand in C and played with e_cutscene_play_data (e_engine.h). Every list
 * is sorted by t, and no t is past the duration.
 */

/* How the camera reaches a key from the one before (e_cut_camera.ease). */
enum {
    E_CUT_LINEAR = 0,   /* at a constant speed */
    E_CUT_SMOOTH = 1,   /* starting and ending gently */
    E_CUT_JUMP = 2      /* not at all: it jumps there at the key's time */
};

/* A camera key. 32 bytes. */
typedef struct e_cut_camera {
    e_fx    t;
    e_fx    pos[3];       /* world metres */
    e_fx    target[3];    /* the point looked at */
    uint8_t ease;         /* E_CUT_* */
    uint8_t pad[3];
} e_cut_camera;

/* An actor key. Between two keys the actor moves in a straight line and turns
 * the shortest way. 20 bytes. */
typedef struct e_cut_pose {
    e_fx    t;
    e_fx    pos[3];       /* feet / origin, world metres */
    e_angle yaw;
    int16_t anim;         /* from this key on: an animation of the actor's
                             character, -1: the rest pose */
} e_cut_pose;

#define E_CUT_ACTOR_PLAYER 0x01u   /* the actor stands for the player's
                                      character: the game hides its own and
                                      moves it to the final pose */

/* An actor: an object drawn along its keys, without physics or collisions,
 * for as long as the cutscene runs. 12 bytes on the devices. */
typedef struct e_cut_actor {
    const e_cut_pose *keys;
    uint16_t nkeys;       /* >= 1 */
    uint16_t prefab;
    uint8_t  flags;       /* E_CUT_ACTOR_* */
    uint8_t  pad[3];
} e_cut_actor;

/* Something the game reacts to (e_cutscene_event). 8 bytes. */
typedef struct e_cut_event {
    e_fx     t;
    uint16_t id;          /* DATA_EVENT_<NAME> */
    uint16_t pad;
} e_cut_event;

/* A subtitle. Two of them are never on screen together. 16 bytes on the
 * devices. */
typedef struct e_cut_subtitle {
    e_fx        t;
    e_fx        duration; /* seconds on screen; 0: the cutscene clock stops at
                             t until the player presses the advance button */
    const char *speaker;  /* UTF-8, shown above the text, or NULL */
    const char *text;     /* UTF-8, its lines separated by '\n' */
} e_cut_subtitle;

/* One cutscene. 32 bytes on the devices. */
typedef struct e_cutscene {
    const e_cut_camera   *camera;     /* ncamera keys, or NULL: the camera
                                         stays where the game left it */
    const e_cut_actor    *actors;     /* nactors, <= E_CUTSCENE_MAX_ACTORS */
    const e_cut_event    *events;
    const e_cut_subtitle *subtitles;
    e_fx     duration;                /* > 0, waits not counted */
    uint16_t ncamera;
    uint16_t nactors;
    uint16_t nevents;
    uint16_t nsubtitles;
    uint16_t scene;                   /* the scene it plays in (DATA_SCENE_*) */
    uint16_t pad;
} e_cutscene;

/* ------------------------------------------------------------------------- */
/* The whole game                                                            */
/* ------------------------------------------------------------------------- */

/*
 * Root of the game data (data.h declares the instance, g_game_data).
 * The map is chunks_w x chunks_h chunks, row-major:
 *     chunk (cx, cz) = chunks[cz * chunks_w + cx]
 * so the world spans X in [0, chunks_w * E_CHUNK_SIZE) and Z likewise.
 */
/* A spawn point of a scene (version 7). 16 bytes. */
typedef struct e_spawn {
    e_fx     pos[3];               /* feet position, world metres */
    e_angle  yaw;
    uint16_t pad;
} e_spawn;

/*
 * One scene (version 7: every scene of the project is an e_game_data). The
 * scenes share their palettes' colours, textures, materials, meshes and
 * prefabs (the same pointers); each has its own map, roads, volumes, props,
 * spawns, sky and fog (and the palette whose shade LUT blends to its fog
 * colour). The game switches with e_set_scene (e_engine.h).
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

    e_color  sky_color;            /* clear colour (fog_color is the fog's) */
    uint8_t  ambient;              /* light of a face facing away from the sun,
                                      0-255, used when relighting rotated faces */
    uint8_t  pad;

    e_fx     sun_dir[3];           /* unit vector pointing towards the sun,
                                      world space (x, y, z) */
    e_fx     spawn_pos[3];         /* player spawn, world metres (x, y, z) */
    e_angle  spawn_yaw;            /* player spawn heading */
    uint16_t pad2;

    const e_road_graph *roads;     /* road graph (version 3), or NULL when the
                                      map has no road (or the scene says
                                      "roads": false); see e_roads.h */

    /* Distance fog (version 4, the scene's environment.fog). Faces blend towards
     * fog_color from view depth fog_start (fog level 0) to fog_end (the last
     * level, pure fog_color), and the shade LUT is built for fog_color.
     * 0 <= fog_start < fog_end <= E_DRAW_DISTANCE; fog off is
     * fog_start = fog_end = E_DRAW_DISTANCE. fog_end == 0 (hand-built test
     * data) means the defaults E_FOG_START and E_DRAW_DISTANCE. */
    e_fx     fog_start;
    e_fx     fog_end;
    e_color  fog_color;            /* colour of full fog (default: sky_color) */
    uint16_t pad3;

    /* Volumes, instances and props (version 6). */
    const e_volume   *volumes;     /* nvolumes, or NULL */
    const e_instance *instances;   /* every instance, chunk after chunk (each
                                      chunk's `instances` points into it), or
                                      NULL */
    const e_prop     *props;       /* nprops, or NULL */
    uint16_t nvolumes;
    uint16_t ninstances;
    uint16_t nprops;
    uint16_t pad4;

    /* Scenes (version 7). */
    const e_spawn *spawns;         /* nspawns, alphabetical: DATA_SPAWN_<SCENE>_<NAME>
                                      in data.h (spawn_pos is one of them) */
    const struct e_game_data *const *scenes; /* nscenes, alphabetical:
                                      DATA_SCENE_<NAME>; the same table in every
                                      scene, NULL in hand-built data */
    e_fx     camera_dist;          /* follow camera distance in this scene,
                                      metres; 0: the game's default */
    uint16_t nspawns;
    uint16_t nscenes;
    uint16_t scene;                /* this scene's index in `scenes` */
    uint16_t pad5;

    /* Text (version 12), the same in every scene. */
    const e_font *font;            /* NULL: the game draws no text */
    const char *const *texts;      /* ntexts UTF-8 strings, alphabetical by
                                      name (DATA_TEXT_*), or NULL; read them
                                      with e_text */
    uint16_t ntexts;
    uint16_t pad6;

    /* Cutscenes (version 13), the same in every scene. */
    const e_cutscene *cutscenes;   /* ncutscenes, alphabetical
                                      (DATA_CUTSCENE_*), or NULL */
    uint16_t ncutscenes;
    uint16_t pad7;
} e_game_data;

/* ------------------------------------------------------------------------- */
/* Layout checks                                                             */
/* ------------------------------------------------------------------------- */

E_STATIC_ASSERT(sizeof(e_vtx16) == 6, e_vtx16_is_6_bytes);
E_STATIC_ASSERT(sizeof(e_face) == 12, e_face_is_12_bytes);
E_STATIC_ASSERT(sizeof(e_uv) == 4, e_uv_is_4_bytes);
E_STATIC_ASSERT(sizeof(e_material) == 4, e_material_is_4_bytes);
E_STATIC_ASSERT(sizeof(e_instance) == 16, e_instance_is_16_bytes);
E_STATIC_ASSERT(sizeof(e_cell) == 4, e_cell_is_4_bytes);
E_STATIC_ASSERT(sizeof(e_slope) == 6, e_slope_is_6_bytes);
E_STATIC_ASSERT(sizeof(e_vxz) == 8, e_vxz_is_8_bytes);
E_STATIC_ASSERT(sizeof(e_volref) == 6, e_volref_is_6_bytes);
E_STATIC_ASSERT(sizeof(e_prop) == 8, e_prop_is_8_bytes);
E_STATIC_ASSERT(sizeof(e_spawn) == 16, e_spawn_is_16_bytes);
E_STATIC_ASSERT(sizeof(void *) != 4 || sizeof(e_font) == 12, e_font_is_12_bytes);
E_STATIC_ASSERT(sizeof(e_cut_camera) == 32, e_cut_camera_is_32_bytes);
E_STATIC_ASSERT(sizeof(e_cut_pose) == 20, e_cut_pose_is_20_bytes);
E_STATIC_ASSERT(sizeof(e_cut_event) == 8, e_cut_event_is_8_bytes);
E_STATIC_ASSERT(sizeof(void *) != 4 || sizeof(e_cut_actor) == 12, e_cut_actor_is_12_bytes);
E_STATIC_ASSERT(sizeof(void *) != 4 || sizeof(e_cutscene) == 32, e_cutscene_is_32_bytes);
E_STATIC_ASSERT(E_CHUNK_CELL_COUNT == 256, chunk_has_256_cells);
E_STATIC_ASSERT(sizeof(e_road_node) == 12, e_road_node_is_12_bytes);
E_STATIC_ASSERT(sizeof(e_road_lane) == 24, e_road_lane_is_24_bytes);
E_STATIC_ASSERT(E_LIGHT_LEVELS_LOG2 <= 8 && E_FOG_LEVELS_LOG2 <= 8,
                light_and_fog_levels_fit_in_a_byte);
E_STATIC_ASSERT(E_TEXTURE_MAX_LOG2 <= 8, texture_coordinates_fit);

#endif /* E_ASSETS_H */
