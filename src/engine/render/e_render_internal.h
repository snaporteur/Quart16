/*
 * e_render_internal.h - what the stages of the frame pipeline share: the data
 * of one frame, lighting and fog, and the stage entry points. Included by the
 * renderer's modules only; the public interface and the description of the
 * pipeline are in e_rendering.h.
 *
 * Fixed-point formats
 *   world and view positions   e_fx (16.16 metres), view = camera-relative
 *   screen vertices            e_rvert (28.4 pixels, invz = E_INVZ_K / Z)
 *   texture coordinates        16.16 texels
 */
#ifndef E_RENDER_INTERNAL_H
#define E_RENDER_INTERNAL_H

#include "e_rendering.h"

/* The smallest view depth of an on-screen point per metre of distance from the
 * camera (e_config.h): 9/11, rounded down. */
#define E_RENDER_DEPTH_PER_DISTANCE E_FX_FRAC(E_FRUSTUM_CORNER_DEN, E_FRUSTUM_CORNER_NUM)

/* Skirt: how far below its base a grid side or the bottom of a static
 * instance mesh is extended. The ground in front hides the extension; it
 * covers the one-pixel cracks of the T-junctions where a wall meets a ground
 * polygon whose edge has more vertices than the wall's (a building's single
 * bottom edge against one ground polygon per cell row). */
#define E_RENDER_SKIRT E_FX_FRAC(1, 8)

/* e_render_tri.plane of a triangle without a horizontal plane. */
#define E_RENDER_NO_PLANE 0xFFu

E_STATIC_ASSERT(E_RENDER_MAX_PLANES < E_RENDER_NO_PLANE, plane_indices_fit_in_a_byte);
E_STATIC_ASSERT(E_BAND_COUNT <= 16, band_range_fits_in_two_nibbles);

/* How a kept triangle is textured (e_render_tri.kind). */
enum {
    E_RENDER_FLAT = 0,   /* one colour */
    E_RENDER_TEX = 1,    /* perspective-correct texture, the face's e_uv */
    E_RENDER_FLOOR = 2   /* on a cached horizontal plane (flat when its material
                            has no texture) */
};

/* A kept triangle: 12 bytes, no pointers. */
typedef struct e_render_tri {
    uint16_t v[3];     /* screen vertices */
    uint8_t  kind;     /* E_RENDER_FLAT, _TEX, _FLOOR */
    uint8_t  mat;      /* material index */
    uint8_t  light;    /* light level, 0 .. E_LIGHT_LEVELS - 1 */
    uint8_t  fog;      /* fog level of the whole triangle (unsliced cases) */
    uint8_t  plane;    /* E_RENDER_FLOOR: index into the plane cache */
    uint8_t  bands;    /* first band (low nibble) and last band (high nibble) */
} e_render_tri;

/* A horizontal plane of the frame: its fog rows and its floor mapping. */
typedef struct e_render_plane {
    e_fx    y;
    uint8_t texw;      /* log2 width of its texture, or the "flat" marker of the
                          plane cache (e_render_emit.h) */
    uint8_t sliced;    /* fog per row (a floor below the camera) */
    uint8_t pad[2];
    /* Fog level L covers the rows [rows[L + 1], rows[L]); rows[0] is +inf and
     * rows[E_FOG_LEVELS] -inf. */
    int32_t rows[E_FOG_LEVELS + 1];
    e_floor floor;     /* textured planes only */
} e_render_plane;

/* How a kept instance is drawn (e_render_inst.kind). */
enum {
    E_RENDER_INST_MESH = 0,    /* u.mesh */
    E_RENDER_INST_BOX = 1,     /* a box with the extents of u.mesh, in `mat` */
    E_RENDER_INST_PARTS = 2,   /* the posed parts of u.character */
    E_RENDER_INST_SPRITE = 3   /* cell `aux` of u.sprite */
};

/* An instance or dynamic object that passed culling, with its level of detail:
 * 36 bytes on the calculators. The union's member is never NULL. */
typedef struct e_render_inst {
    union {
        const e_mesh      *mesh;
        const e_character *character;
        const e_impostor  *sprite;
    } u;
    e_vec3   pos;
    e_fx     zfog;       /* LOD depth, which gives the fog level */
    e_fx     time;       /* E_RENDER_INST_PARTS: seconds into the animation */
    e_angle  yaw;
    e_angle  pitch, roll; /* 0 for the common, upright case */
    uint16_t aux;        /* E_RENDER_INST_PARTS: the animation; _SPRITE: the cell */
    uint8_t  kind;       /* E_RENDER_INST_* */
    uint8_t  mat;        /* E_RENDER_INST_BOX: its material */
    uint8_t  mirror;     /* E_RENDER_INST_SPRITE: flipped */
    uint8_t  skirt;      /* static instance: extend its bottom (E_RENDER_SKIRT) */
} e_render_inst;

/* The data of the frame being rendered: on the stack of e_renderer_frame, its
 * buffers in the frame arena. */
typedef struct e_render_frame {
    e_renderer *r;
    const e_game_data *data;
    e_world *w;
    e_arena *arena;             /* the per-frame arena */
    e_view view;

    /* The buffers, each with its count and capacity (0 when the arena could not
     * hold them: everything is then dropped). */
    e_rvert *verts;
    uint32_t nverts, vcap;
    e_render_tri *tris;
    uint32_t ntris, tcap;
    uint32_t nbin;              /* bin entries the kept triangles need */
    e_render_plane *planes;
    uint32_t nplanes, pcap, last_plane;
    e_render_inst *inst;
    uint32_t ninst, icap;
    uint8_t chunk_visible[E_MAX_ACTIVE_CHUNKS];  /* by active chunk index */

    uint32_t submitted, dropped, transformed, chunks;  /* e_stats counters */
} e_render_frame;

/* The triangles of the frame sorted by band, and the setup cache. */
typedef struct e_render_bins {
    uint32_t count[E_BAND_COUNT], start[E_BAND_COUNT];
    uint16_t *tri;              /* band b draws tri[start[b] .. + count[b]) */
    e_rtri **setups;            /* per triangle: its kept setup, or NULL; NULL
                                   itself without a cache */
} e_render_bins;

/* ---- Lighting and fog ---------------------------------------------------- */

/* The compiler's light formula for a unit normal (16.16):
 * ambient + (255 - ambient) * max(0, n.sun). */
static E_INLINE uint8_t e_render_light(const e_game_data *d, e_fx nx, e_fx ny, e_fx nz)
{
    int64_t dot = ((int64_t)nx * d->sun_dir[0] + (int64_t)ny * d->sun_dir[1] +
                   (int64_t)nz * d->sun_dir[2]) >> 16;
    int32_t amb = d->ambient, l;
    if (dot < 0) dot = 0;
    if (dot > E_FX_ONE) dot = E_FX_ONE;
    l = amb + (int32_t)(((int64_t)(255 - amb) * dot + E_FX_HALF) >> 16);
    return (uint8_t)(l > 255 ? 255 : l);
}

/* The light level of the shade LUT for a face of material m lit at `light`. */
static E_INLINE uint8_t e_render_light_level(const e_material *m, uint8_t light)
{
    return (m->flags & E_MAT_UNLIT) ? (uint8_t)(E_LIGHT_LEVELS - 1)
                                    : (uint8_t)(light >> (8 - E_LIGHT_LEVELS_LOG2));
}

/* The fog level of material m at depth z. */
static E_INLINE uint8_t e_render_fog_level(const e_renderer *r, const e_material *m, e_fx z)
{
    uint8_t f = 0;
    int k;
    if (m->flags & E_MAT_NO_FOG) return 0;
    for (k = 1; k < E_FOG_LEVELS; k++) f = (uint8_t)(f + (z >= r->fog_z[k]));
    return f;
}

/* A lower bound of the view depth of any on-screen point over the rectangle
 * [x0, x1] x [z0, z1] of the ground plane: 9/11 of the camera's Chebyshev
 * distance to it. */
static E_INLINE e_fx e_render_min_depth(const e_view *v, e_fx x0, e_fx x1, e_fx z0, e_fx z1)
{
    e_fx dx = e_fxmax(0, e_fxmax(x0 - v->pos.x, v->pos.x - x1));
    e_fx dz = e_fxmax(0, e_fxmax(z0 - v->pos.z, v->pos.z - z1));
    return e_fxmul(e_fxmax(dx, dz), E_RENDER_DEPTH_PER_DISTANCE);
}

/* ---- Stages, in the order e_renderer_frame runs them --------------------- */

/* Stage 1 (e_render_cull.c): moves the active chunk set to the camera, marks
 * the visible chunks and fills the instance list. */
void e_render_cull(e_render_frame *f);

/* Stage 2 (e_render_transform.c): turns the visible chunks and instances into
 * screen vertices and triangles. */
void e_render_transform(e_render_frame *f);

/* End of stage 2 (e_render_bands.c): sorts the triangles by band and
 * allocates the setup cache (when r->raster_path asks for it). */
void e_render_bin(e_render_frame *f, e_render_bins *bins);

/* Stage 3 (e_render_bands.c): draws and presents every band. Stores the time
 * spent drawing and the time spent in the callbacks, in microseconds. */
void e_render_draw_bands(e_render_frame *f, const e_render_bins *bins, e_target_fn target,
                         e_present_fn present, void *user, uint32_t *raster_us,
                         uint32_t *present_us);

#endif /* E_RENDER_INTERNAL_H */
