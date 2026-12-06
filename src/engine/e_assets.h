/*
 * e_assets.h - read-only game data formats: the contract with workflow/compiler/.
 *
 * The asset compiler (workflow/compiler) emits data.c, a tree of
 * `static const` objects of these types rooted at one e_game_data. The engine
 * reads them in place, from flash; nothing here is ever written at runtime.
 *
 * Any change to a struct, a flag or a constant of this file must be made
 * together with the matching compiler change, and must bump E_ASSETS_VERSION.
 * Struct sizes that do not depend on the pointer size are pinned with
 * E_STATIC_ASSERT at the end of the file.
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
 * Rotations: e_angles. Yaw is around +Y; positive turns counter-clockwise seen
 * from above (+X towards -Z). An instance may also be tilted (pitch and roll,
 * e_instance).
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
#define E_ASSETS_VERSION 22u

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
 * unrotated mesh and the sun of the start scene, 0 (darkest) to 255 (full).
 * It is exact for instances whose yaw is 0, in the scenes with that sun
 * (e_game_data.relight 0). For rotated instances the engine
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
 * The table is packed: a row only holds the `ncolors` entries the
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
 * E_DRAW_DISTANCE. In the far view the last distance, and the levels that reach
 * it, are multiplied by E_FAR_SCALE; the levels before keep theirs.
 */
/* ------------------------------------------------------------------------- */
/* Sprite impostors (any prefab may have them)                               */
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
/* Limbed characters                                                         */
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
    uint8_t impostor_texture;         /* reserved, E_NO_TEXTURE */
    uint8_t flags;                    /* reserved, 0 */
    uint8_t pad;
    const e_character *character;     /* limbed character, or NULL; its parts
                                         are posed at the full level
                                         (e_draw_prefab_anim) */
    const e_impostor *impostor;       /* sprites for the impostor level, or
                                         NULL: a box */
} e_prefab;

/*
 * One placed prefab. 16 bytes. The position is relative to the origin of the
 * chunk that holds the instance (its minimum X/Z corner, at Y = 0), in 8.8
 * metres; an instance belongs to the chunk that contains its position, and the
 * chunk bounding box includes the instance's bounding sphere.
 * An instance's collisions and zones are its object's volumes, placed in the
 * world by the compiler (e_volume). Instances are numbered in the
 * order of e_game_data.instances: chunk after chunk, in each chunk's order.
 */
typedef struct e_instance {
    uint16_t prefab;    /* index into e_game_data.prefabs */
    int16_t  x, y, z;   /* pivot position in the chunk, 8.8 metres */
    e_angle  yaw;       /* rotation around +Y; multiples of E_ANGLE_QUARTER are
                           the common, cheapest case */
    e_angle  pitch;     /* tilt: R = Ry(yaw) Rx(pitch) Rz(roll), as */
    e_angle  roll;      /* e_draw_prefab_rot; 0 and 0 for an upright object */
    uint16_t entity;    /* 0: scenery, always there; else 1 + the index of its
                           entity (e_logic_data.ents), which may hide it */
} e_instance;

/* ------------------------------------------------------------------------- */
/* Cells and chunks                                                          */
/* ------------------------------------------------------------------------- */

/* e_cell.flags */
#define E_CELL_SOLID    0x01u /* impassable column from the ground up to `height`;
                                 it blocks bodies and the camera ray. For the
                                 map border and hand-built maps: compiled
                                 scenes use volumes */
                              /* 0x02: unused */
#define E_CELL_NO_FLOOR 0x04u /* the grid does not draw this cell's top: an
                                 instance mesh covers it (buildings, ramps) */
#define E_CELL_WATER    0x08u /* water (scene flag 8): whoever stands on the
                                 cell top drowns, a vehicle sinks
                                 (e_world_in_water); the AI's walkers do not
                                 step on it */
#define E_CELL_SLOPED   0x10u /* the corners differ: `slope` indexes the
                                 chunk's e_slope table */
#define E_CELL_STEEP    0x20u /* a triangle of the slope rises more than 45
                                 degrees: a wall for movement (e_world.h); only
                                 with E_CELL_SLOPED */
#define E_CELL_WALK     0x40u /* pedestrians may walk there (the scene's walk
                                 grid, less the cells the scenery fills) */
#define E_CELL_CROSSING 0x80u /* a pedestrian crossing, with E_CELL_WALK */

/*
 * One 2 m x 2 m grid cell. 4 bytes.
 * `height` is the top of the cell in E_HEIGHT_STEP units (0.25 m): the floor
 * the player stands on, or the top of a solid column. `ground` is the material
 * of the cell's top surface, which the renderer draws as a horizontal face at
 * that height (unless E_CELL_NO_FLOOR); the vertical sides between cells of
 * different heights use the same material.
 *
 * A sloped cell (E_CELL_SLOPED) has four corner heights, stored in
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
 * The corners of a sloped cell. 6 bytes. Heights in E_HEIGHT_STEP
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
 * chunk->pvs_far has the same masks for the far view (E_FAR_VIEW): the window
 * and the distance are E_FAR_CHUNKS_SIDE and E_FAR_DISTANCE, and the bit is
 * (dz + 2) * E_FAR_CHUNKS_SIDE + (dx + 2).
 * The compiler's algorithm is described in workflow/compiler/src/pvs.rs. It assumes
 * that SOLID cells, and the cells a hiding volume covers (solid, collision or
 * occluder role), are opaque columns (what draws them fills them) and that the
 * camera is never inside one.
 */

/* ------------------------------------------------------------------------- */
/* Volumes, zones and props                                                  */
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
    uint16_t instance;     /* index into e_game_data.instances, E_LOGIC_NONE
                              for the zone of an entity without an object */
    uint8_t  npts;
    uint8_t  flags;        /* E_VOL_* */
    uint8_t  tag;          /* zones: DATA_TAG_<TAG> in data.h, else 0 */
    uint8_t  pad;
    uint16_t entity;       /* as e_instance.entity */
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

/* e_chunk.pvs_far in the generated data, whose masks are compiled only with the
 * far view. */
#if E_FAR_VIEW
#  define E_FAR_PVS(p) (p)
#else
#  define E_FAR_PVS(p) NULL
#endif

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
    const uint32_t   *pvs_far;    /* E_PVS_MASKS masks of the far view, or NULL
                                     like pvs (always NULL without E_FAR_VIEW) */
    const e_slope    *slopes;     /* nslopes corner sets of the sloped cells,
                                     or NULL */
    const e_volref   *vols;       /* nvols volumes that overlap the chunk, or
                                     NULL */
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
/* Road graph                                                                */
/* ------------------------------------------------------------------------- */

/*
 * The road network the traffic AI drives on, made by the compiler
 * (workflow/compiler/src/roads.rs) from the nodes and links of the scene's
 * traffic file (docs/formats.md 4.3). Read in place from flash through
 * e_roads.h.
 *
 * Model:
 *   - a node is a point where roads meet, bend or stop;
 *   - a road joins two nodes in a straight line, at any angle. It has up to two
 *     lanes per direction, and keeps right: driving east (+X), the lane is on
 *     the south (+Z) side of the middle line. One-way roads are centred on it;
 *   - a lane starts and stops at the radius of its nodes (at the node itself at
 *     the end of a road). Between the end of a lane and the start of the next
 *     is the junction, which the driver crosses on its own;
 *   - the exits of a lane are the lanes it may go on to: those of the other
 *     roads of its end node, or the way back when there is none;
 *   - the routes tell, for a lane and a node, the exit that leads there.
 *
 * Units: positions are unsigned, in E_ROAD_POS units of 1/16 m (0 to
 * 4096 m), world X / Y / Z like everything else; directions are unit vectors in
 * Q14 (E_ROAD_DIR_ONE = 1.0); headings are e_angles like instance yaws (0
 * faces -Z, counter-clockwise seen from above, so the forward vector of
 * heading h is (-sin h, -cos h)).
 *
 * Layout: nodes are sorted by (z, x) and lanes by (start node, heading), so
 * the lanes leaving node n are lanes[n.first_lane .. n.first_lane + n.nout),
 * by increasing heading.
 * Flash: 12 B per node, 32 B per lane, 2 B per exit, 1 B per lane and node, and
 * the lists of the chunks.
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
#define E_ROAD_NODE_DEAD_END 0x01u /* a single road reaches it: cars turn round
                                      there */
#define E_ROAD_NODE_JUNCTION 0x02u /* three roads or more meet there */
#define E_ROAD_NODE_NO_TURNS 0x04u /* the drivers do not take turns to cross
                                      it */

/* e_road_lane.reverse of a one-way road. */
#define E_ROAD_NO_LANE  0xFFFFu
/* An entry of e_road_graph.routes: the lane does not lead to the node. */
#define E_ROAD_NO_ROUTE 0xFFu

/* A node of the road graph. 12 bytes. */
typedef struct e_road_node {
    uint16_t x, y, z;     /* E_ROAD_POS units */
    uint16_t radius;      /* of the junction, E_ROAD_POS; half the width of the
                             road at a dead end */
    uint16_t first_lane;  /* first outgoing lane (index into lanes) */
    uint8_t  nout;        /* number of outgoing lanes */
    uint8_t  flags;       /* E_ROAD_NODE_* */
} e_road_node;

/*
 * One lane: a straight, one-way stretch of a road from node `from` to node
 * `to`. 32 bytes.
 * The point at distance s (0 <= s <= length) along the lane is
 *     (x0, z0) + s * (dx, dz)
 * and (x1, z1) is the point at s = length. A car driving it faces `heading`.
 */
typedef struct e_road_lane {
    uint16_t x0, z0;      /* start point, E_ROAD_POS units */
    uint16_t x1, z1;      /* end point, E_ROAD_POS units */
    uint16_t y0, y1;      /* heights of both, E_ROAD_POS units */
    uint16_t length;      /* E_ROAD_POS units, <= E_ROAD_MAX_LANE_M m */
    e_angle  heading;     /* direction of travel as a yaw */
    int16_t  dx, dz;      /* unit direction of travel, Q14 (E_ROAD_DIR_ONE) */
    uint16_t from, to;    /* start and end nodes (indices into nodes) */
    uint16_t reverse;     /* a lane of the same road, the other way, or
                             E_ROAD_NO_LANE */
    uint16_t first_exit;  /* exits[first_exit .. first_exit + nexit) */
    uint8_t  nexit;       /* >= 1 */
    uint8_t  width;       /* E_ROAD_POS units */
    uint8_t  speed;       /* limit, m/s; 0: none */
    uint8_t  pad;
} e_road_lane;

/* The road graph of a map (e_game_data.roads). */
typedef struct e_road_graph {
    const e_road_node *nodes;     /* nnodes nodes */
    const e_road_lane *lanes;     /* nlanes lanes */
    const uint16_t *exits;        /* lanes (indices into lanes) */
    const uint8_t  *routes;       /* routes[lane * nnodes + node]: the exit of
                                     the lane to take to reach the node (0 when
                                     the lane ends there), or
                                     E_ROAD_NO_ROUTE */
    const uint16_t *chunk_first;  /* one per chunk, and one more */
    const uint16_t *chunk_lanes;  /* the lanes over chunk c:
                                     [chunk_first[c] .. chunk_first[c + 1]) */
    uint16_t nnodes;
    uint16_t nlanes;
} e_road_graph;

/* ------------------------------------------------------------------------- */
/* Text                                                                      */
/* ------------------------------------------------------------------------- */

/*
 * The bitmap font: `nglyphs` glyphs of w x h pixels, one bit per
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
/* Cutscenes                                                                 */
/* ------------------------------------------------------------------------- */

/*
 * A cutscene: a camera track, actors moved along their own tracks, events for
 * the game and subtitles, over one clock in seconds. The compiler makes them
 * from projects/<game>/cutscenes/ (docs/formats.md section 6); they can also be written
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
/* Entities and gamestates (e_logic.h, docs/formats.md sections 9 and 10)    */
/* ------------------------------------------------------------------------- */

/* "None" of every 16-bit index below. */
#define E_LOGIC_NONE 0xFFFFu
/* e_ent.scene of an entity that belongs to no scene (the player). */
#define E_ENT_NO_SCENE 0xFFu

/* e_ent.cls: the engine's classes, in the order of
 * workflow/compiler/src/classes.json (the generated data checks it). The game's
 * own follow: DATA_CLASS_<NAME>. The play classes only do something when the
 * game registers e_play_classes (e_play_classes.h). */
enum {
    E_CLASS_PROP_STATIC = 0,
    E_CLASS_PLAYER = 1,            /* entity 0, always there */
    E_CLASS_LOGIC_RELAY = 2,
    E_CLASS_LOGIC_AUTO = 3,
    E_CLASS_LOGIC_TIMER = 4,
    E_CLASS_MATH_COUNTER = 5,
    E_CLASS_LOGIC_BRANCH = 6,
    E_CLASS_LOGIC_LOADGROUP = 7,
    E_CLASS_TRIGGER_MULTIPLE = 8,
    E_CLASS_TRIGGER_ONCE = 9,
    E_CLASS_FUNC_BUTTON = 10,
    E_CLASS_PROP_DYNAMIC = 11,
    E_CLASS_NPC_SPAWNER = 12,      /* play */
    E_CLASS_VEHICLE_SPAWNER = 13,  /* play */
    E_CLASS_TRIGGER_HURT = 14,     /* play */
    E_CLASS_GAME_EVENTS = 15,      /* play */
    E_CLASS_UI_PANEL = 16,         /* ui */
    E_CLASS_UI_BUTTON = 17,        /* ui */
    E_CLASS_ITEM_PICKUP = 18,      /* play */
    E_CLASS_FUNC_DOOR = 19,        /* play */
    E_CLASS_FUNC_DOOR_ROTATING = 20, /* play */
    E_CLASS_GAME = 21              /* first class of the game */
};

/* Inputs of the engine's classes; the game's follow (DATA_IN_<NAME>). */
enum {
    E_IN_ENABLE = 0, E_IN_DISABLE, E_IN_TOGGLE, E_IN_KILL,
    E_IN_FIRE_USER1, E_IN_FIRE_USER2, E_IN_FIRE_USER3, E_IN_FIRE_USER4,
    E_IN_HURT, E_IN_HEAL, E_IN_DIE, E_IN_TRIGGER, E_IN_START, E_IN_STOP,
    E_IN_ADD, E_IN_SUBTRACT, E_IN_SET_VALUE, E_IN_TEST, E_IN_LOAD, E_IN_UNLOAD,
    E_IN_PRESS, E_IN_SHOW, E_IN_HIDE, E_IN_ENABLE_COLLISION,
    E_IN_DISABLE_COLLISION, E_IN_SPAWN, E_IN_REMOVE,
    E_IN_GO_TO, E_IN_FOLLOW, E_IN_FLEE_FROM, E_IN_STAY, E_IN_WANDER, E_IN_ATTACK,
    E_IN_OPEN, E_IN_CLOSE,
    E_IN_GAME
};

/* Outputs, likewise (DATA_OUT_<NAME>). */
enum {
    E_OUT_ON_USER1 = 0, E_OUT_ON_USER2, E_OUT_ON_USER3, E_OUT_ON_USER4,
    E_OUT_ON_DEATH, E_OUT_ON_HURT, E_OUT_ON_REVIVED, E_OUT_ON_ENTER_VEHICLE,
    E_OUT_ON_LEAVE_VEHICLE, E_OUT_ON_TRIGGER, E_OUT_ON_MAP_SPAWN, E_OUT_ON_TIMER,
    E_OUT_OUT_VALUE, E_OUT_ON_HIT_MIN, E_OUT_ON_HIT_MAX, E_OUT_ON_TRUE,
    E_OUT_ON_FALSE, E_OUT_ON_LOADED, E_OUT_ON_UNLOADED, E_OUT_ON_START_TOUCH,
    E_OUT_ON_END_TOUCH, E_OUT_ON_PRESSED, E_OUT_ON_SPAWN, E_OUT_ON_ARRIVED,
    E_OUT_ON_TARGET_DEAD, E_OUT_ON_ENTERED,
    E_OUT_ON_ACTOR_DIED, E_OUT_ON_PLAYER_KILL, E_OUT_ON_VEHICLE_HIT,
    E_OUT_ON_SHOW, E_OUT_ON_HIDE, E_OUT_ON_CANCEL, E_OUT_ON_FOCUS, E_OUT_ON_TAKEN,
    E_OUT_ON_OPENED, E_OUT_ON_CLOSED,
    E_OUT_GAME
};

/* Keys of the engine's classes: indices into the entity's keys. */
enum { E_KEY_TIMER_SECONDS = 0, E_KEY_TIMER_REPEAT, E_KEY_TIMER_START_ON };
enum { E_KEY_COUNTER_INITIAL = 0, E_KEY_COUNTER_MIN, E_KEY_COUNTER_MAX };
enum { E_KEY_BRANCH_INITIAL = 0 };
enum { E_KEY_LOADGROUP_GROUP = 0 };
enum { E_KEY_TRIGGER_ACTIVATOR = 0, E_KEY_TRIGGER_VEHICLE, E_KEY_TRIGGER_WAIT };
/* trigger_once has the first two only. */
enum { E_KEY_BUTTON_ONCE = 0 };
enum { E_KEY_PROP_HIDDEN = 0, E_KEY_PROP_SOLID };
enum { E_KEY_NPC_TYPE = 0, E_KEY_NPC_AUTO, E_KEY_NPC_AI, E_KEY_NPC_RUN,
       E_KEY_NPC_CALM, E_KEY_NPC_OBJECT };
enum { E_KEY_VEHICLE_TYPE = 0, E_KEY_VEHICLE_AUTO, E_KEY_VEHICLE_OBJECT };
enum { E_KEY_HURT_DAMAGE = 0, E_KEY_HURT_INTERVAL };
enum { E_KEY_PICKUP_RADIUS = 0, E_KEY_PICKUP_RESPAWN };
enum { E_KEY_DOOR_X = 0, E_KEY_DOOR_Y, E_KEY_DOOR_Z, E_KEY_DOOR_SPEED, E_KEY_DOOR_WAIT,
       E_KEY_DOOR_OPEN, E_KEY_DOOR_USE };
enum { E_KEY_ROTATING_ANGLE = 0, E_KEY_ROTATING_SPEED, E_KEY_ROTATING_WAIT,
       E_KEY_ROTATING_OPEN, E_KEY_ROTATING_USE };

/* e_ent.flags */
#define E_ENT_START_DISABLED 0x01u
#define E_ENT_RESET          0x02u /* back to its initial state whenever its
                                      scene is entered */

/* An entity: something placed in a scene that sends and receives messages. Its
 * state is in RAM (e_logic.h). 28 bytes. */
typedef struct e_ent {
    e_fx     pos[3];        /* world metres */
    e_angle  yaw;
    uint16_t instance;      /* index into its scene's instances, or E_LOGIC_NONE */
    uint16_t first_key;     /* its keys, in its class's order */
    uint16_t first_output;
    uint16_t slot;          /* its value in RAM, or E_LOGIC_NONE */
    uint16_t group;         /* loadgroup, or E_LOGIC_NONE: always loaded */
    uint8_t  cls;           /* E_CLASS_* or DATA_CLASS_* */
    uint8_t  scene;         /* its scene, or E_ENT_NO_SCENE */
    uint8_t  noutputs;
    uint8_t  flags;         /* E_ENT_* */
} e_ent;

/* Who receives a message (e_ent_output.to, e_gs_action.to). */
enum {
    E_TO_ENTITY = 0,        /* entity `target` */
    E_TO_ACTIVATOR = 1,
    E_TO_CALLER = 2,
    E_TO_MACHINE = 3        /* gamestate `target`; `input` is its listen id */
};

#define E_OUTPUT_HAS_PARAM 0x01u /* `param` replaces the value of the output */

/* One message sent when an output of an entity fires. A source line with several
 * targets is several of them. 16 bytes. */
typedef struct e_ent_output {
    int32_t  param;
    e_fx     delay;         /* seconds */
    uint16_t target;
    uint16_t once;          /* bit set when it has fired, or E_LOGIC_NONE */
    uint8_t  output;        /* E_OUT_* */
    uint8_t  input;         /* E_IN_* */
    uint8_t  to;            /* E_TO_* */
    uint8_t  flags;         /* E_OUTPUT_* */
} e_ent_output;

/* A loadgroup: entities that come and go together. 8 bytes. */
typedef struct e_loadgroup {
    uint16_t first_ent, nents;
    uint8_t  scene;
    uint8_t  start_loaded;
    uint16_t pad;
} e_loadgroup;

/* e_gs_rule.kind */
enum {
    E_GS_ON_OUTPUT = 0,     /* listen id `arg` */
    E_GS_ON_VAR = 1,        /* the machine's variable `arg` was written */
    E_GS_ON_RESULT = 2,     /* its child ended with result `arg` (its own
                               number), or any with E_LOGIC_NONE */
    E_GS_AFTER = 3          /* `time` seconds in the state */
};

/* "When this happens, if these hold, do that". 16 bytes. */
typedef struct e_gs_rule {
    e_fx     time;
    uint16_t arg;
    uint16_t first_cond, first_action;
    uint8_t  kind;
    uint8_t  nconds, nactions;
    uint8_t  pad[3];
} e_gs_rule;

/* e_gs_cond.op */
enum { E_GS_IF_FLAG = 0, E_GS_IF_VAR = 1, E_GS_IF_RESULT = 2, E_GS_IF_SCENE = 3 };
/* e_gs_cond.cmp */
enum { E_GS_EQ = 0, E_GS_NE, E_GS_LT, E_GS_LE, E_GS_GT, E_GS_GE };

/* index is a flag, a variable or a result bit, or unused: its value (0 or 1 for
 * a flag or a result, the current scene) is compared with `value`. 8 bytes. */
typedef struct e_gs_cond {
    int32_t  value;
    uint16_t index;
    uint8_t  op, cmp;
} e_gs_cond;

/* e_gs_action.op */
enum {
    E_GS_SEND = 0, E_GS_SET, E_GS_ADD, E_GS_SET_FLAG, E_GS_CLEAR_FLAG,
    E_GS_SNAPSHOT, E_GS_GOTO, E_GS_FINISH, E_GS_RESTORE
};

/* 16 bytes. */
typedef struct e_gs_action {
    int32_t  value;         /* param, or the value set or added */
    e_fx     delay;         /* SEND */
    uint16_t target;        /* entity, variable, flag, state or result bit */
    uint8_t  op;            /* E_GS_* */
    uint8_t  input;         /* SEND: E_IN_* */
    uint8_t  to;            /* SEND: E_TO_* */
    uint8_t  pad[3];
} e_gs_action;

/* A value the game reads from the current state (DATA_STATE_<NAME>). 8 bytes. */
typedef struct e_gs_datum {
    int32_t  value;
    uint8_t  key;
    uint8_t  pad[3];
} e_gs_datum;

/* A state. 20 bytes. */
typedef struct e_gs_state {
    uint16_t first_rule, first_enter, first_exit, first_group, first_datum;
    uint16_t run;           /* machine run while in the state, or E_LOGIC_NONE */
    uint8_t  nrules, nenter, nexit, ngroups, ndata;
    uint8_t  pad[3];
} e_gs_state;

/* A gamestate machine. 20 bytes. */
typedef struct e_gs_machine {
    uint16_t first_state, first_rule, first_group, first_datum;
    uint16_t first_var;
    uint16_t start;         /* absolute index into states */
    uint8_t  nstates, nrules, ngroups, ndata, nvars;
    uint8_t  pad[3];
} e_gs_machine;

/* Everything above, shared by every scene. */
typedef struct e_logic_data {
    const e_ent        *ents;      /* [0] is the player */
    const e_ent_output *outputs;
    const int32_t      *keys;
    const e_loadgroup  *groups;
    const e_gs_machine *machines;
    const e_gs_state   *states;
    const e_gs_rule    *rules;
    const e_gs_cond    *conds;
    const e_gs_action  *actions;
    const e_gs_datum   *data;
    const uint16_t     *lists;     /* the groups of machines and states */
    const int32_t      *vars;      /* initial values */
    const uint16_t     *slots;     /* the entity of each value */
    const uint16_t     *roots;     /* the machines started with the game */
    uint16_t nents, ngroups, nmachines, nonce, nslots, nvars;
    uint16_t nflags, nresults;
    uint16_t nroots, pad;
} e_logic_data;

/* ------------------------------------------------------------------------- */
/* User interface (docs/ui.md, docs/formats.md section 11)                   */
/* ------------------------------------------------------------------------- */

/* "None" of the 8-bit indices. */
#define E_UI_NONE 0xFFu

/* An image of the panels, in colours of its own: never lit nor fogged, shown
 * pixel for pixel. 16 bytes (32-bit). */
typedef struct e_ui_image {
    const uint8_t *texels;   /* w * h indices, row-major */
    const e_color *palette;  /* entry 0 is the transparent pixels' */
    uint16_t w, h;           /* pixels, at most the screen */
    uint8_t  transparent;    /* 1: it has transparent pixels */
    uint8_t  pad[3];
} e_ui_image;

/* e_ui_widget.kind */
enum { E_UI_RECT = 0, E_UI_TEXT, E_UI_IMAGE, E_UI_BAR, E_UI_BUTTON };
/* e_ui_widget.align: what of the text is at x. */
enum { E_UI_LEFT = 0, E_UI_CENTER, E_UI_RIGHT };
/* e_ui_widget.flags */
#define E_UI_FILL 0x01u   /* what is behind the text, or the bar, is drawn */
#define E_UI_DIM  0x02u   /* rectangle: darkens instead of filling */
/* Directions of e_ui_widget.nav. */
enum { E_UI_UP = 0, E_UI_DOWN, E_UI_TOWARDS_LEFT, E_UI_TOWARDS_RIGHT };

/* In e_ui_widget.text, one of these then '!' + the number of a value stand for
 * the value, or for the text of the game (e_text) that it numbers. The third,
 * alone, stands for the text the panel was last shown with (input Show). */
#define E_UI_CODE_VALUE 1
#define E_UI_CODE_TEXT  2
#define E_UI_CODE_SHOWN 3

/* A piece of a panel. 44 bytes (32-bit). */
typedef struct e_ui_widget {
    const char *text;        /* text, button: UTF-8 with codes; else NULL */
    int32_t  max;            /* bar: the value that fills it, > 0 */
    int32_t  cond_value;     /* it is there while value `cond` `cmp` this */
    int16_t  x, y;           /* pixels */
    uint16_t w, h;           /* rectangle, bar, button; else 0 */
    e_color  color;          /* filling, or what is behind the text */
    e_color  text_color;     /* text; what is behind the bar */
    e_color  focus_color, focus_text_color; /* a button with the focus */
    uint16_t ent;            /* button: its entity */
    uint16_t image;          /* image: index into e_ui_data.images */
    uint8_t  kind;           /* E_UI_RECT... */
    uint8_t  align;          /* E_UI_LEFT... */
    uint8_t  flags;          /* E_UI_FILL, E_UI_DIM */
    uint8_t  value;          /* bar: the value it shows */
    uint8_t  cond;           /* value, E_UI_NONE: always there */
    uint8_t  cmp;            /* E_GS_EQ... */
    uint8_t  nav[4];         /* button: the widget the focus goes to (E_UI_UP...),
                                E_UI_NONE: none */
    uint8_t  pad[2];
} e_ui_widget;

/* e_ui_panel.background */
enum { E_UI_BG_NONE = 0, E_UI_BG_DIM, E_UI_BG_OPAQUE };

/* A panel: a menu, which takes the buttons, or an overlay. 16 bytes (32-bit). */
typedef struct e_ui_panel {
    const e_ui_widget *widgets; /* nwidgets, in the order they are drawn */
    uint16_t ent;            /* its entity; its buttons' follow */
    e_color  color;          /* of an opaque background */
    uint16_t open;           /* E_BTN_* bit that shows it, 0: none */
    uint8_t  nwidgets;       /* <= E_UI_MAX_WIDGETS */
    uint8_t  menu;
    uint8_t  pause;          /* menu: the game stands still under it */
    uint8_t  shown;          /* there from the start */
    uint8_t  background;     /* menu: E_UI_BG_* */
    uint8_t  pad;
} e_ui_panel;

typedef struct e_ui_data {
    const e_ui_panel *panels;   /* alphabetical: DATA_UI_PANEL_<NAME> */
    const e_ui_image *images;   /* or NULL */
    const uint8_t *overlays;    /* the overlays, in drawing order, or NULL */
    uint8_t npanels, nimages, noverlays;
    uint8_t nvalues;            /* DATA_UI_VALUE_<NAME> */
} e_ui_data;

/* ------------------------------------------------------------------------- */
/* The whole game                                                            */
/* ------------------------------------------------------------------------- */

/*
 * Root of the game data (data.h declares the instance, g_game_data).
 * The map is chunks_w x chunks_h chunks, row-major:
 *     chunk (cx, cz) = chunks[cz * chunks_w + cx]
 * so the world spans X in [0, chunks_w * E_CHUNK_SIZE) and Z likewise.
 */
/* A spawn point of a scene. 16 bytes. */
typedef struct e_spawn {
    e_fx     pos[3];               /* feet position, world metres */
    e_angle  yaw;
    uint16_t pad;
} e_spawn;

/*
 * One scene: every scene of the project is an e_game_data. The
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
    uint8_t  relight;              /* 1: e_face.light is for the sun of another
                                      scene (the start one), so it is always
                                      recomputed; 0: it is for this one */

    e_fx     sun_dir[3];           /* unit vector pointing towards the sun,
                                      world space (x, y, z) */
    e_fx     spawn_pos[3];         /* player spawn, world metres (x, y, z) */
    e_angle  spawn_yaw;            /* player spawn heading */
    uint16_t pad2;

    const e_road_graph *roads;     /* road graph, or NULL when the
                                      scene has no traffic; see e_roads.h */

    /* Distance fog (the scene's environment.fog). Faces blend towards
     * fog_color from view depth fog_start (fog level 0) to fog_end (the last
     * level, pure fog_color), and the shade LUT is built for fog_color.
     * 0 <= fog_start < fog_end <= E_DRAW_DISTANCE; fog off is
     * fog_start = fog_end = E_DRAW_DISTANCE. fog_end == 0 (hand-built test
     * data) means the defaults E_FOG_START and E_DRAW_DISTANCE. */
    e_fx     fog_start;
    e_fx     fog_end;
    e_color  fog_color;            /* colour of full fog (default: sky_color) */
    uint16_t pad3;

    /* Volumes, instances and props. */
    const e_volume   *volumes;     /* nvolumes, or NULL */
    const e_instance *instances;   /* every instance, chunk after chunk (each
                                      chunk's `instances` points into it), or
                                      NULL */
    const e_prop     *props;       /* nprops, or NULL */
    uint16_t nvolumes;
    uint16_t ninstances;
    uint16_t nprops;
    uint16_t pad4;

    /* Scenes. */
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

    /* Text, the same in every scene. */
    const e_font *font;            /* NULL: the game draws no text */
    const char *const *texts;      /* ntexts UTF-8 strings, alphabetical by
                                      name (DATA_TEXT_*), or NULL; read them
                                      with e_text */
    uint16_t ntexts;
    uint16_t pad6;

    /* Cutscenes, the same in every scene. */
    const e_cutscene *cutscenes;   /* ncutscenes, alphabetical
                                      (DATA_CUTSCENE_*), or NULL */
    uint16_t ncutscenes;
    uint16_t pad7;

    const e_logic_data *logic;     /* entities and gamestates, the same in every
                                      scene, or NULL */
    const e_ui_data *ui;           /* panels and their images, the same in every
                                      scene, or NULL */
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
E_STATIC_ASSERT(sizeof(e_ent) == 28, e_ent_is_28_bytes);
E_STATIC_ASSERT(sizeof(e_ent_output) == 16, e_ent_output_is_16_bytes);
E_STATIC_ASSERT(sizeof(e_gs_rule) == 16, e_gs_rule_is_16_bytes);
E_STATIC_ASSERT(sizeof(e_gs_action) == 16, e_gs_action_is_16_bytes);
E_STATIC_ASSERT(sizeof(e_gs_state) == 20, e_gs_state_is_20_bytes);
E_STATIC_ASSERT(sizeof(e_gs_machine) == 20, e_gs_machine_is_20_bytes);
E_STATIC_ASSERT(sizeof(void *) != 4 || sizeof(e_ui_image) == 16, e_ui_image_is_16_bytes);
E_STATIC_ASSERT(sizeof(void *) != 4 || sizeof(e_ui_widget) == 44, e_ui_widget_is_44_bytes);
E_STATIC_ASSERT(sizeof(void *) != 4 || sizeof(e_ui_panel) == 16, e_ui_panel_is_16_bytes);
E_STATIC_ASSERT(E_CHUNK_CELL_COUNT == 256, chunk_has_256_cells);
E_STATIC_ASSERT(sizeof(e_road_node) == 12, e_road_node_is_12_bytes);
E_STATIC_ASSERT(sizeof(e_road_lane) == 32, e_road_lane_is_32_bytes);
E_STATIC_ASSERT(E_LIGHT_LEVELS_LOG2 <= 8 && E_FOG_LEVELS_LOG2 <= 8,
                light_and_fog_levels_fit_in_a_byte);
E_STATIC_ASSERT(E_TEXTURE_MAX_LOG2 <= 8, texture_coordinates_fit);

#endif /* E_ASSETS_H */
