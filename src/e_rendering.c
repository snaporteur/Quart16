/*
 * e_rendering.c - the frame pipeline (task T7). The design is described in
 * e_rendering.h; this file follows its three stages: cull, transform (grid
 * surfaces, meshes, near clipping, binning) and bands.
 *
 * Fixed-point formats
 *   world and view positions   e_fx (16.16 metres), view = camera-relative
 *   screen vertices            e_rvert (28.4 pixels, invz = E_INVZ_K / Z)
 *   texture coordinates        16.16 texels
 */
#include "e_rendering.h"
#include "e_anim.h"

#include <string.h>

/* Index of a pipeline vertex that has not been projected yet, and of one that
 * could not be (vertex buffer full). */
#define R_IDX_UNSET 0xFFFFu
#define R_IDX_FULL  0xFFFEu
#define R_NO_PLANE  0xFFu
#define R_FLAT_TEXW 0xFFu   /* plane key of untextured planes */

/* Skirt: how far below its base a grid side or the bottom of a static
 * instance mesh is extended. The ground in front hides the extension; it
 * covers the one-pixel cracks of the T-junctions where a wall meets a ground
 * polygon whose edge has more vertices than the wall's (a building's single
 * bottom edge against one ground polygon per cell row). */
#define R_SKIRT E_FX_FRAC(1, 8)

/* North and south grid sides are cut into pieces of R_SIDE_PIECE cells (at
 * the chunk-local x multiple of it), the bits of R_SIDE_SPLIT. */
#define R_SIDE_PIECE 2
#define R_SIDE_SPLIT 0x5554u   /* bits 2, 4, ..., 14 */

/* The smallest view depth of an on-screen point per metre of distance from the
 * camera (e_config.h): 9/11, rounded down. */
#define R_DEPTH_PER_DISTANCE E_FX_FRAC(E_FRUSTUM_CORNER_DEN, E_FRUSTUM_CORNER_NUM)

E_STATIC_ASSERT(E_MAX_VERTS < R_IDX_FULL, vertex_indices_leave_room_for_markers);
E_STATIC_ASSERT(E_RENDER_MAX_PLANES < R_NO_PLANE, plane_indices_fit_in_a_byte);
E_STATIC_ASSERT(E_BAND_COUNT <= 16, band_range_fits_in_two_nibbles);
E_STATIC_ASSERT(E_CHUNK_CELLS == 16, grid_masks_assume_16_cell_chunks);

enum { R_FLAT = 0, R_TEX = 1, R_FLOOR = 2 };

/* A kept triangle: 12 bytes, no pointers. */
typedef struct r_tri {
    uint16_t v[3];     /* screen vertices */
    uint8_t  kind;     /* R_FLAT, R_TEX, R_FLOOR */
    uint8_t  mat;      /* material index */
    uint8_t  light;    /* light level, 0 .. E_LIGHT_LEVELS - 1 */
    uint8_t  fog;      /* fog level of the whole triangle (unsliced cases) */
    uint8_t  plane;    /* R_FLOOR: index into the plane cache */
    uint8_t  bands;    /* first band (low nibble) and last band (high nibble) */
} r_tri;

/* A horizontal plane of the frame: its fog rows and its floor mapping. */
typedef struct r_plane {
    e_fx    y;
    uint8_t texw;      /* log2 width of its texture, R_FLAT_TEXW when flat */
    uint8_t sliced;    /* fog per row (a floor below the camera) */
    uint8_t pad[2];
    /* Fog level L covers the rows [rows[L + 1], rows[L]); rows[0] is +inf and
     * rows[E_FOG_LEVELS] -inf. */
    int32_t rows[E_FOG_LEVELS + 1];
    e_floor floor;     /* textured planes only */
} r_plane;

/* A vertex being transformed: view-space position, screen vertex once used. */
typedef struct r_pv {
    e_vec3   p;
    uint16_t idx;
} r_pv;

/* A kept instance. A NULL mesh never occurs; `impostor` replaces it with a box
 * of its extents in material `mat`. */
enum {
    R_INST_MESH = 0,    /* u.mesh */
    R_INST_BOX = 1,     /* a box with the extents of u.mesh, in `mat` */
    R_INST_PARTS = 2,   /* the posed parts of u.character */
    R_INST_SPRITE = 3   /* cell `aux` of u.sprite */
};

typedef struct r_inst {
    union {
        const e_mesh      *mesh;
        const e_character *character;
        const e_impostor  *sprite;
    } u;
    e_vec3  pos;
    e_fx    zfog;      /* LOD depth, which gives the fog level */
    e_fx    time;      /* R_INST_PARTS: seconds into the animation */
    e_angle yaw;
    e_angle pitch, roll; /* 0 for the common, upright case */
    uint16_t aux;      /* R_INST_PARTS: the animation; R_INST_SPRITE: the cell */
    uint8_t kind;      /* R_INST_* */
    uint8_t mat;       /* R_INST_BOX */
    uint8_t mirror;    /* R_INST_SPRITE: flipped */
    uint8_t skirt;     /* static instance: extend its bottom (R_SKIRT) */
} r_inst;

/* What a triangle is drawn with. */
typedef struct r_attr {
    uint8_t kind, mat, light, fog, plane, cull;
    const e_uv *uv;    /* R_TEX: the face's 3 e_uv, else NULL */
} r_attr;

typedef struct r_ctx {
    e_renderer *r;
    const e_game_data *data;
    const e_world *w;
    e_arena *frame;
    e_view view;

    e_rvert *verts;
    uint32_t nverts, vcap;
    r_tri *tris;
    uint32_t ntris, tcap;
    uint32_t nbin;                 /* bin entries the kept triangles need */
    r_plane *planes;
    uint32_t nplanes, pcap, last_plane;
    r_inst *inst;
    uint32_t ninst, icap;
    uint8_t path;                  /* E_RASTER_PATH_* (e_renderer.raster_path) */
    e_rtri **cache;                /* per triangle: its kept setup, or NULL; NULL
                                      itself when the arena had no room */
    void *free_flat, *free_tex;    /* recycled e_rtri / e_rtri_tex slots (r_slot) */

    uint32_t submitted, dropped, transformed, chunks;
} r_ctx;

/* ------------------------------------------------------------------------- */
/* Lighting and fog                                                          */
/* ------------------------------------------------------------------------- */

/* The compiler's light formula for a unit normal (16.16). */
static uint8_t r_light(const e_game_data *d, e_fx nx, e_fx ny, e_fx nz)
{
    int64_t dot = ((int64_t)nx * d->sun_dir[0] + (int64_t)ny * d->sun_dir[1] +
                   (int64_t)nz * d->sun_dir[2]) >> 16;
    int32_t amb = d->ambient, l;
    if (dot < 0) dot = 0;
    if (dot > E_FX_ONE) dot = E_FX_ONE;
    l = amb + (int32_t)(((int64_t)(255 - amb) * dot + E_FX_HALF) >> 16);
    return (uint8_t)(l > 255 ? 255 : l);
}

static E_INLINE uint8_t r_light_level(const e_material *m, uint8_t light)
{
    return (m->flags & E_MAT_UNLIT) ? (uint8_t)(E_LIGHT_LEVELS - 1)
                                    : (uint8_t)(light >> (8 - E_LIGHT_LEVELS_LOG2));
}

static E_INLINE uint8_t r_fog_level(const e_renderer *r, const e_material *m, e_fx z)
{
    uint8_t f = 0;
    int k;
    if (m->flags & E_MAT_NO_FOG) return 0;
    for (k = 1; k < E_FOG_LEVELS; k++) f = (uint8_t)(f + (z >= r->fog_z[k]));
    return f;
}

/* ------------------------------------------------------------------------- */
/* Init and submission                                                       */
/* ------------------------------------------------------------------------- */

int e_renderer_init(e_renderer *r, const e_game_data *data, e_arena *persistent)
{
    memset(r, 0, sizeof(*r));
    r->use_pvs = 1;
    r->band_color = E_ARENA_NEW(persistent, e_color, E_SCREEN_W * E_BAND_H);
    r->band_depth = E_ARENA_NEW(persistent, uint16_t, E_SCREEN_W * E_BAND_H);
    if (r->band_color == NULL || r->band_depth == NULL) return 0;
    e_renderer_set_data(r, data);
    return 1;
}

void e_renderer_set_data(e_renderer *r, const e_game_data *data)
{
    int k;
    r->data = data;
    r->ndynamic = 0;
    e_overlay_clear(&r->overlay);

    /* Fog level L at depth Z is round((L_max) * (Z - start) / (end - start)):
     * level k starts at start + (k - 1/2) / L_max * (end - start). start and
     * end come from the game data (the scene's fog); fog_end == 0 (hand-built
     * data) means the E_FOG_START / E_DRAW_DISTANCE defaults. With the fog off
     * (start == end == E_DRAW_DISTANCE) every level starts at the far plane, so
     * nothing on screen is fogged. */
    {
        e_fx fs = E_FOG_START, fe = E_DRAW_DISTANCE;
        if (data->fog_end > 0) {
            fs = data->fog_start;
            fe = data->fog_end;
        }
        E_ASSERT(fs >= 0 && fs <= fe && fe <= E_DRAW_DISTANCE);
        r->fog_z[0] = 0;
        for (k = 1; k < E_FOG_LEVELS; k++) {
            r->fog_z[k] = fs + (e_fx)(((int64_t)(fe - fs) * (2 * k - 1)) /
                                      (2 * (E_FOG_LEVELS - 1)));
        }
    }

    r->light_top = r_light(data, 0, E_FX_ONE, 0);
    r->light_side[0] = r_light(data, E_FX_ONE, 0, 0);
    r->light_side[1] = r_light(data, -E_FX_ONE, 0, 0);
    r->light_side[2] = r_light(data, 0, 0, E_FX_ONE);
    r->light_side[3] = r_light(data, 0, 0, -E_FX_ONE);
}

static int r_submit(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                    e_angle roll, int anim, e_fx time)
{
    e_dynamic *d;
    if (prefab >= r->data->nprefabs || r->ndynamic >= E_MAX_DYNAMIC) {
        r->dynamic_dropped++;
        return 0;
    }
    d = &r->dynamic[r->ndynamic++];
    d->pos = pos;
    d->time = time;
    d->prefab = prefab;
    d->yaw = yaw;
    d->pitch = pitch;
    d->roll = roll;
    d->anim = (int16_t)(anim < 0 || anim > 255 ? -1 : anim);
    return 1;
}

int e_renderer_submit(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw)
{
    return r_submit(r, prefab, pos, yaw, 0, 0, -1, 0);
}

int e_renderer_submit_anim(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, int anim,
                           e_fx time)
{
    return r_submit(r, prefab, pos, yaw, 0, 0, anim, time);
}

int e_renderer_submit_rot(e_renderer *r, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                          e_angle roll)
{
    return r_submit(r, prefab, pos, yaw, pitch, roll, -1, 0);
}

/* ------------------------------------------------------------------------- */
/* Near clipping                                                             */
/* ------------------------------------------------------------------------- */

/* The point of segment [i, o] on Z = E_NEAR, from the inside end i. */
static void r_clip_point(e_clipv *out, const e_clipv *i, const e_clipv *o)
{
    int64_t num = (int64_t)E_NEAR - i->p.z;    /* <= 0 */
    int64_t den = (int64_t)o->p.z - i->p.z;    /* < 0 */
    out->p.x = i->p.x + (e_fx)(((int64_t)o->p.x - i->p.x) * num / den);
    out->p.y = i->p.y + (e_fx)(((int64_t)o->p.y - i->p.y) * num / den);
    out->p.z = E_NEAR;
    out->u = (int32_t)((int64_t)i->u + ((int64_t)o->u - i->u) * num / den);
    out->v = (int32_t)((int64_t)i->v + ((int64_t)o->v - i->v) * num / den);
}

int e_clip_near(const e_clipv in[3], e_clipv out[4])
{
    int n = 0, k;
    for (k = 0; k < 3; k++) {
        const e_clipv *a = &in[k], *b = &in[k == 2 ? 0 : k + 1];
        int ain = a->p.z >= E_NEAR, bin = b->p.z >= E_NEAR;
        if (ain) out[n++] = *a;
        if (ain != bin) {
            if (ain)
                r_clip_point(&out[n++], a, b);
            else
                r_clip_point(&out[n++], b, a);
        }
    }
    return n;
}

/* ------------------------------------------------------------------------- */
/* Triangle emission                                                         */
/* ------------------------------------------------------------------------- */

static uint16_t r_vert_new(r_ctx *c, e_vec3 p, int32_t u, int32_t v)
{
    e_rvert *o;
    if (c->nverts >= c->vcap) return R_IDX_FULL;
    o = &c->verts[c->nverts];
    if (!e_view_project(&c->view, p, o)) return R_IDX_FULL;
    o->u = u;
    o->v = v;
    return (uint16_t)c->nverts++;
}

static E_INLINE uint16_t r_vert_get(r_ctx *c, r_pv *pv)
{
    if (pv->idx == R_IDX_UNSET) pv->idx = r_vert_new(c, pv->p, 0, 0);
    return pv->idx;
}

/* Bands [b0, b1] whose rows a screen triangle covers; 0 when it covers no
 * pixel of the screen. */
static int r_band_range(const e_rvert *a, const e_rvert *b, const e_rvert *d, int *b0, int *b1)
{
    int32_t xmin = a->x, xmax = a->x, ymin = a->y, ymax = a->y, r0, r1;
    if (b->x < xmin) xmin = b->x;
    if (b->x > xmax) xmax = b->x;
    if (d->x < xmin) xmin = d->x;
    if (d->x > xmax) xmax = d->x;
    if (b->y < ymin) ymin = b->y;
    if (b->y > ymax) ymax = b->y;
    if (d->y < ymin) ymin = d->y;
    if (d->y > ymax) ymax = d->y;
    /* Covered pixels: [ceil(min - 0.5), ceil(max - 0.5)) on each axis. */
    if (((xmax + 7) >> 4) <= 0 || ((xmin + 7) >> 4) >= E_SCREEN_W) return 0;
    r0 = (ymin + 7) >> 4;
    r1 = (ymax + 7) >> 4;
    if (r0 < 0) r0 = 0;
    if (r1 > E_SCREEN_H) r1 = E_SCREEN_H;
    if (r0 >= r1) return 0;
    *b0 = r0 / E_BAND_H;
    *b1 = (r1 - 1) / E_BAND_H;
    return 1;
}

static E_INLINE int64_t r_area2(const e_rvert *a, const e_rvert *b, const e_rvert *d)
{
    return (int64_t)(b->x - a->x) * (d->y - a->y) - (int64_t)(b->y - a->y) * (d->x - a->x);
}

/* Appends a triangle to the list and counts its bin entries (limits only). */
static void r_keep(r_ctx *c, uint16_t i0, uint16_t i1, uint16_t i2, const r_attr *at, int b0,
                   int b1)
{
    r_tri *t;
    if (c->ntris >= c->tcap || c->nbin + (uint32_t)(b1 - b0 + 1) > E_MAX_BIN_ENTRIES) {
        c->dropped++;
        return;
    }
    c->nbin += (uint32_t)(b1 - b0 + 1);
    t = &c->tris[c->ntris++];
    t->v[0] = i0;
    t->v[1] = i1;
    t->v[2] = i2;
    t->kind = at->kind;
    t->mat = at->mat;
    t->light = at->light;
    t->fog = at->fog;
    t->plane = at->plane;
    t->bands = (uint8_t)(b0 | (b1 << 4));
}

static E_INLINE int r_rvert_eq(const e_rvert *p, const e_rvert *q)
{
    return p->x == q->x && p->y == q->y && p->u == q->u && p->v == q->v && p->invz == q->invz;
}

/*
 * A triangle that reaches beyond the guard band (task T10): clipped once
 * here rather than in every band it touches. Its polygon is kept as the fan
 * of e_raster_clip_guard, in that order and with those vertex orders, which
 * is what e_raster_tri_* draws for the whole triangle (pixel-identical); the
 * new vertices are appended to the vertex buffer (the copies of the original
 * ones reuse their index). Each piece gets its own, tighter band range. The
 * whole triangle is kept or, past a limit, dropped as one.
 */
static void r_store_clipped(r_ctx *c, uint16_t i0, uint16_t i1, uint16_t i2, const r_attr *at)
{
    e_rvert poly[E_RASTER_CLIP_MAX];
    uint16_t idx[E_RASTER_CLIP_MAX], src[3];
    int8_t band0[E_RASTER_CLIP_MAX], band1[E_RASTER_CLIP_MAX];
    uint8_t used[E_RASTER_CLIP_MAX];
    uint32_t nv = 0, nt = 0, nb = 0;
    int n, k, j;

    src[0] = i0;
    src[1] = i1;
    src[2] = i2;
    n = e_raster_clip_guard(&c->verts[i0], &c->verts[i1], &c->verts[i2], poly);
    memset(used, 0, sizeof(used));
    for (k = 1; k + 1 < n; k++) {
        int b0, b1;
        band0[k] = -1;
        band1[k] = -1;
        if (r_area2(&poly[0], &poly[k], &poly[k + 1]) == 0 ||
            !r_band_range(&poly[0], &poly[k], &poly[k + 1], &b0, &b1))
            continue; /* draws nothing */
        band0[k] = (int8_t)b0;
        band1[k] = (int8_t)b1;
        used[0] = used[k] = used[k + 1] = 1;
        nt++;
        nb += (uint32_t)(b1 - b0 + 1);
    }
    for (k = 0; k < n; k++) {
        idx[k] = R_IDX_UNSET;
        if (!used[k]) continue;
        for (j = 0; j < 3; j++) {
            if (r_rvert_eq(&poly[k], &c->verts[src[j]])) {
                idx[k] = src[j];
                break;
            }
        }
        nv += idx[k] == R_IDX_UNSET;
    }
    if (nt == 0) return;
    if (c->nverts + nv > c->vcap || c->ntris + nt > c->tcap || c->nbin + nb > E_MAX_BIN_ENTRIES) {
        c->dropped++;
        return;
    }
    for (k = 0; k < n; k++) {
        if (used[k] && idx[k] == R_IDX_UNSET) {
            idx[k] = (uint16_t)c->nverts;
            c->verts[c->nverts++] = poly[k];
        }
    }
    for (k = 1; k + 1 < n; k++) {
        if (band0[k] >= 0) r_keep(c, idx[0], idx[k], idx[k + 1], at, band0[k], band1[k]);
    }
}

/* Keeps one screen triangle: zero-area / backface / off-screen rejection,
 * band range, guard band, limits. */
static void r_store(r_ctx *c, uint16_t i0, uint16_t i1, uint16_t i2, const r_attr *at,
                    int cull)
{
    const e_rvert *a = &c->verts[i0], *b = &c->verts[i1], *d = &c->verts[i2];
    int64_t area = r_area2(a, b, d);
    int b0, b1;

    if (area == 0 || (cull && area > 0)) return; /* front faces have area < 0 */
    if (!r_band_range(a, b, d, &b0, &b1)) return;
    if (c->path != E_RASTER_PATH_LEGACY && !e_raster_in_guard(a, b, d)) {
        r_store_clipped(c, i0, i1, i2, at);
        return;
    }
    r_keep(c, i0, i1, i2, at, b0, b1);
}

/* One triangle in view space: near clipping, projection, store. */
static void r_emit(r_ctx *c, r_pv *a, r_pv *b, r_pv *d, const r_attr *at)
{
    r_pv *pv[3];
    uint16_t idx[4];
    int inside = 0, n, k;

    pv[0] = a;
    pv[1] = b;
    pv[2] = d;
    c->submitted++;
    for (k = 0; k < 3; k++) inside += pv[k]->p.z >= E_NEAR;
    if (inside == 0) return;

    if (inside == 3) {
        for (k = 0; k < 3; k++) {
            if (at->uv != NULL)
                idx[k] = r_vert_new(c, pv[k]->p, (int32_t)at->uv[k].u * (1 << (16 - E_UV_SHIFT)),
                                    (int32_t)at->uv[k].v * (1 << (16 - E_UV_SHIFT)));
            else
                idx[k] = r_vert_get(c, pv[k]);
            if (idx[k] >= R_IDX_FULL) {
                c->dropped++;
                return;
            }
        }
        r_store(c, idx[0], idx[1], idx[2], at, at->cull);
        return;
    }

    {
        e_clipv in[3], out[4];
        for (k = 0; k < 3; k++) {
            in[k].p = pv[k]->p;
            in[k].u = at->uv ? (int32_t)at->uv[k].u * (1 << (16 - E_UV_SHIFT)) : 0;
            in[k].v = at->uv ? (int32_t)at->uv[k].v * (1 << (16 - E_UV_SHIFT)) : 0;
        }
        n = e_clip_near(in, out);
        if (n < 3) return;
        for (k = 0; k < n; k++) {
            idx[k] = r_vert_new(c, out[k].p, out[k].u, out[k].v);
            if (idx[k] >= R_IDX_FULL) {
                c->dropped++;
                return;
            }
        }
        if (at->cull) {
            /* Every vertex is in front now, so the projection keeps the
             * winding: cull on the polygon's signed area. */
            int64_t area = 0;
            for (k = 0; k < n; k++) {
                const e_rvert *p = &c->verts[idx[k]], *q = &c->verts[idx[k + 1 < n ? k + 1 : 0]];
                area += (int64_t)p->x * q->y - (int64_t)q->x * p->y;
            }
            if (area >= 0) return;
        }
        for (k = 1; k + 1 < n; k++) r_store(c, idx[0], idx[k], idx[k + 1], at, 0);
    }
}

/* ------------------------------------------------------------------------- */
/* Horizontal planes                                                         */
/* ------------------------------------------------------------------------- */

/* The cached plane (y, texw), set up on first use; R_NO_PLANE when full. */
static uint8_t r_plane_get(r_ctx *c, e_fx y, uint8_t texw)
{
    const e_view *v = &c->view;
    r_plane *pl;
    e_fx h;
    uint32_t i;
    int k;

    if (c->last_plane < c->nplanes) {
        pl = &c->planes[c->last_plane];
        if (pl->y == y && pl->texw == texw) return (uint8_t)c->last_plane;
    }
    for (i = 0; i < c->nplanes; i++) {
        if (c->planes[i].y == y && c->planes[i].texw == texw) {
            c->last_plane = i;
            return (uint8_t)i;
        }
    }
    if (c->nplanes >= c->pcap) return R_NO_PLANE;

    pl = &c->planes[c->nplanes];
    memset(pl, 0, sizeof(*pl));
    pl->y = y;
    pl->texw = texw;
    h = e_fxsub_sat(v->pos.y, y);
    pl->sliced = h > 0;
    pl->rows[0] = INT32_MAX;
    pl->rows[E_FOG_LEVELS] = INT32_MIN;
    if (pl->sliced) {
        /* Row y (centre y + 0.5) sees the plane at depth Z = h / D(y), with
         * D(y) = up.y * (y + 0.5 - cy) / focal - fwd.y (e_raster.c). The rows
         * at depth >= fog_z[k] are y + 0.5 <= Y_k with
         *     Y_k = cy + focal * (h / fog_z[k] + fwd.y) / up.y,
         * i.e. y < floor(Y_k + 0.5). up.y >= cos(E_CAMERA_PITCH_MAX) > 0. */
        for (k = 1; k < E_FOG_LEVELS; k++) {
            int64_t dk = ((int64_t)h << 16) / c->r->fog_z[k];               /* 16.16 */
            int64_t yk = v->cy + (((dk + v->fwd.y) * v->focal) / v->up.y);  /* 16.16 */
            int64_t row = (yk + E_FX_HALF) >> 16;
            if (row < -1) row = -1;
            if (row > E_SCREEN_H + 1) row = E_SCREEN_H + 1;
            pl->rows[k] = (int32_t)row;
        }
    }
    if (texw != R_FLAT_TEXW) {
        /* One texture repeat per cell: 2^texw texels per E_CELL_SIZE. */
        e_fx tpu = (e_fx)(((int64_t)E_FX_ONE << texw) * E_FX_ONE / E_CELL_SIZE);
        e_raster_floor_setup(&pl->floor, &v->floor_cam, y, tpu, 0, 0);
    }
    c->last_plane = c->nplanes;
    return (uint8_t)c->nplanes++;
}

/* Attributes of a horizontal face of material m at height y. */
static void r_floor_attr(r_ctx *c, r_attr *at, uint8_t mat, uint8_t light, e_fx y, e_fx zmean)
{
    const e_material *m = &c->data->materials[mat];
    uint8_t texw = R_FLAT_TEXW;
    if (m->texture != E_NO_TEXTURE) texw = c->data->textures[m->texture].log2w;
    at->mat = mat;
    at->light = r_light_level(m, light);
    at->fog = r_fog_level(c->r, m, zmean);
    at->plane = r_plane_get(c, y, texw);
    at->kind = at->plane == R_NO_PLANE ? R_FLAT : R_FLOOR;
    at->uv = NULL;
}

/* ------------------------------------------------------------------------- */
/* Grid surfaces                                                             */
/* ------------------------------------------------------------------------- */

/* The 16 cells of map row gz inside chunk column ccx, or NULL off the map. */
static const e_cell *r_row(const e_world *w, int ccx, int gz)
{
    const e_chunk *ch;
    if (ccx < 0 || ccx >= w->chunks_w || gz < 0 || gz >= w->cells_h) return NULL;
    ch = &w->data->chunks[(gz >> 4) * w->chunks_w + ccx];
    if (ch->cells == NULL) return NULL; /* compressed: not in version 1 */
    return ch->cells + ((gz & 15) << 4);
}

static E_INLINE uint32_t r_cell_key(const e_cell *c)
{
    return (uint32_t)c->height | ((uint32_t)c->ground << 8) |
           ((uint32_t)(c->flags & (E_CELL_NO_FLOOR | E_CELL_SLOPED)) << 16);
}

/* Bits i (0..15) of the cells of `row` higher than the same cell of `other`
 * (0 when either row is off the map). */
static uint32_t r_higher(const e_cell *row, const e_cell *other)
{
    uint32_t m = 0;
    int i;
    if (row == NULL || other == NULL) return 0;
    for (i = 0; i < 16; i++) m |= (uint32_t)(row[i].height > other[i].height) << i;
    return m;
}

/* Run boundaries of a row: bit i set when a run starts at cell i (0..16);
 * bits 0 and 16 always (the chunk edges). A sloped cell is always a run of
 * its own. */
static uint32_t r_row_breaks(const e_cell *row)
{
    uint32_t m = 1u | (1u << 16);
    int i;
    if (row == NULL) return m;
    for (i = 1; i < 16; i++) {
        if (r_cell_key(&row[i - 1]) != r_cell_key(&row[i]) ||
            ((row[i - 1].flags | row[i].flags) & E_CELL_SLOPED))
            m |= 1u << i;
    }
    return m;
}

static E_INLINE void r_pv_world(r_ctx *c, r_pv *pv, e_fx x, e_fx y, e_fx z)
{
    pv->p = e_mat3_mul_vec(&c->view.rot, e_v3(x - c->view.pos.x, y - c->view.pos.y,
                                               z - c->view.pos.z));
    pv->idx = R_IDX_UNSET;
    c->transformed++;
}

static E_INLINE e_fx r_mean_z(const r_pv *a, const r_pv *b, const r_pv *d)
{
    return (e_fx)(((int64_t)a->p.z + b->p.z + d->p.z) / 3);
}

/* Top of the run [a, b) of row gz (chunk origin gx0), with a vertex at every
 * bit of mask_n on its north edge and of mask_s on its south edge. */
static void r_grid_top(r_ctx *c, int gx0, int gz, int a, int b, const e_cell *cell,
                       uint32_t mask_n, uint32_t mask_s)
{
    r_pv pn[17], ps[17];
    int xn[17], xs[17];
    int nn = 0, ns = 0, i, j;
    e_fx y = e_cell_top(cell);
    e_fx z0 = (e_fx)gz << E_CELL_SHIFT, z1 = z0 + E_CELL_SIZE;
    r_attr at;

    if (c->view.pos.y <= y) return; /* a top is only seen from above */
    if (!e_view_box_visible(&c->view, e_v3((e_fx)(gx0 + a) << E_CELL_SHIFT, y, z0),
                            e_v3((e_fx)(gx0 + b) << E_CELL_SHIFT, y, z1)))
        return;

    for (i = a; i <= b; i++) {
        e_fx x = (e_fx)(gx0 + i) << E_CELL_SHIFT;
        if ((mask_n >> i) & 1u) {
            xn[nn] = i;
            r_pv_world(c, &pn[nn++], x, y, z0);
        }
        if ((mask_s >> i) & 1u) {
            xs[ns] = i;
            r_pv_world(c, &ps[ns++], x, y, z1);
        }
    }

    at.cull = 0;
    i = 0;
    j = 0;
    while (i < nn - 1 || j < ns - 1) {
        r_pv *p0, *p1, *p2;
        if (j == ns - 1 || (i < nn - 1 && xn[i + 1] <= xs[j + 1])) {
            p0 = &pn[i];
            p1 = &pn[i + 1];
            p2 = &ps[j];
            i++;
        } else {
            p0 = &pn[i];
            p1 = &ps[j + 1];
            p2 = &ps[j];
            j++;
        }
        r_floor_attr(c, &at, cell->ground, c->r->light_top, y, r_mean_z(p0, p1, p2));
        r_emit(c, p0, p1, p2, &at);
    }
}

/* A vertical quad from (xa, za) to (xb, zb), from height loa up to hia at the
 * first end and from lob up to hib at the second (lo <= hi at each end; one
 * end may be a single point), in the ground material of `hi_cell`, with light
 * dir (index into light_side). */
static void r_grid_side4(r_ctx *c, e_fx xa, e_fx za, e_fx xb, e_fx zb, e_fx loa, e_fx hia,
                         e_fx lob, e_fx hib, const e_cell *hi_cell, int dir)
{
    const e_material *m = &c->data->materials[hi_cell->ground];
    r_pv p[4];
    r_attr at;
    e_vec3 bmin = e_v3(e_fxmin(xa, xb), e_fxmin(loa, lob), e_fxmin(za, zb));
    e_vec3 bmax = e_v3(e_fxmax(xa, xb), e_fxmax(hia, hib), e_fxmax(za, zb));

    e_fx zfog;

    if (!e_view_box_visible(&c->view, bmin, bmax)) return;
    {
        /* Fog depth: the mean depth of the corners, but at least the smallest
         * depth any on-screen point of the quad can have (its horizontal
         * distance is at least the Chebyshev distance of the camera to the
         * segment): a long quad with corners off-screen gets no less fog than
         * its visible part, which reaches full fog before the window edge. */
        e_fx dx = e_fxmax(0, e_fxmax(bmin.x - c->view.pos.x, c->view.pos.x - bmax.x));
        e_fx dz = e_fxmax(0, e_fxmax(bmin.z - c->view.pos.z, c->view.pos.z - bmax.z));
        zfog = e_fxmul(e_fxmax(dx, dz), R_DEPTH_PER_DISTANCE);
    }
    r_pv_world(c, &p[0], xa, loa - R_SKIRT, za);
    r_pv_world(c, &p[1], xb, lob - R_SKIRT, zb);
    r_pv_world(c, &p[2], xb, hib, zb);
    r_pv_world(c, &p[3], xa, hia, za);
    at.kind = R_FLAT;
    at.mat = hi_cell->ground;
    at.light = r_light_level(m, c->r->light_side[dir]);
    at.plane = R_NO_PLANE;
    at.cull = 0;
    at.uv = NULL;
    /* One fog level for the quad (two would show its diagonal). */
    zfog = e_fxmax(zfog, (e_fx)(((int64_t)p[0].p.z + p[1].p.z + p[2].p.z + p[3].p.z) >> 2));
    at.fog = r_fog_level(c->r, m, zfog);
    r_emit(c, &p[0], &p[1], &p[2], &at);
    r_emit(c, &p[0], &p[2], &p[3], &at);
}

/* A vertical quad between heights lo and hi along the whole segment. */
static E_INLINE void r_grid_side(r_ctx *c, e_fx xa, e_fx za, e_fx xb, e_fx zb, e_fx lo,
                                 e_fx hi, const e_cell *hi_cell, int dir)
{
    r_grid_side4(c, xa, za, xb, zb, lo, hi, lo, hi, hi_cell, dir);
}

/* Corners of each edge of a cell, in the order of r_grid_side_slope: north and
 * south from west to east, west and east from north to south. */
enum { R_EDGE_N = 0, R_EDGE_S = 1, R_EDGE_W = 2, R_EDGE_E = 3 };
static const uint8_t r_edge_corners[4][2] = {
    { E_SLOPE_NW, E_SLOPE_NE }, { E_SLOPE_SW, E_SLOPE_SE },
    { E_SLOPE_NW, E_SLOPE_SW }, { E_SLOPE_NE, E_SLOPE_SE },
};

/* Heights of the ends of edge `edge` of cell (gx, gz). */
static void r_edge(const e_world *w, const e_cell *cell, int gx, int gz, int edge, e_fx *h0,
                   e_fx *h1)
{
    const e_slope *s;
    if (!(cell->flags & E_CELL_SLOPED)) {
        *h0 = *h1 = e_cell_top(cell);
        return;
    }
    s = e_world_slope_at(w, gx, gz);
    *h0 = (e_fx)s->h[r_edge_corners[edge][0]] * E_HEIGHT_STEP;
    *h1 = (e_fx)s->h[r_edge_corners[edge][1]] * E_HEIGHT_STEP;
}

/* One part of a sloped side: from p0 to p1, the low surface (lo0, lo1) up to
 * the high one (hi0, hi1), in the higher cell `hc`. `plus` is 1 when the
 * higher cell is on the plus side (south or east) of the edge, so the face
 * looks to the minus side. */
static void r_slope_part(r_ctx *c, e_fx x0, e_fx z0, e_fx x1, e_fx z1, e_fx lo0, e_fx hi0,
                         e_fx lo1, e_fx hi1, const e_cell *hc, int plus, int along_x)
{
    const e_vec3 *cam = &c->view.pos;
    if (hc->flags & E_CELL_NO_FLOOR) return;
    if (along_x) {
        /* north / south side: the face looks south (2) or north (3) */
        if (plus ? cam->z >= z0 : cam->z <= z0) return;
        r_grid_side4(c, x0, z0, x1, z1, lo0, hi0, lo1, hi1, hc, plus ? 3 : 2);
    } else {
        if (plus ? cam->x >= x0 : cam->x <= x0) return;
        r_grid_side4(c, x0, z0, x1, z1, lo0, hi0, lo1, hi1, hc, plus ? 1 : 0);
    }
}

/* The side on the edge from (x0, z0) to (x1, z1) between cell a (minus side,
 * edge heights a0, a1) and cell b (plus side, b0, b1), when either is sloped:
 * the higher cell's material, two parts with a triangle each when the edges
 * cross. */
static void r_grid_side_slope(r_ctx *c, e_fx x0, e_fx z0, e_fx x1, e_fx z1, e_fx a0, e_fx a1,
                              e_fx b0, e_fx b1, const e_cell *ca, const e_cell *cb,
                              int along_x)
{
    e_fx d0 = a0 - b0, d1 = a1 - b1;
    if (d0 >= 0 && d1 >= 0) {
        if (d0 != 0 || d1 != 0) r_slope_part(c, x0, z0, x1, z1, b0, a0, b1, a1, ca, 0, along_x);
    } else if (d0 <= 0 && d1 <= 0) {
        r_slope_part(c, x0, z0, x1, z1, a0, b0, a1, b1, cb, 1, along_x);
    } else {
        /* The edges cross at t = d0 / (d0 - d1), where both are at hx. */
        int64_t den = (int64_t)d0 - d1;
        e_fx xm = x0 + (e_fx)(((int64_t)(x1 - x0) * d0) / den);
        e_fx zm = z0 + (e_fx)(((int64_t)(z1 - z0) * d0) / den);
        e_fx hm = a0 + (e_fx)(((int64_t)(a1 - a0) * d0) / den);
        if (d0 > 0) {
            r_slope_part(c, x0, z0, xm, zm, b0, a0, hm, hm, ca, 0, along_x);
            r_slope_part(c, xm, zm, x1, z1, hm, hm, a1, b1, cb, 1, along_x);
        } else {
            r_slope_part(c, x0, z0, xm, zm, a0, b0, hm, hm, cb, 1, along_x);
            r_slope_part(c, xm, zm, x1, z1, hm, hm, b1, a1, ca, 0, along_x);
        }
    }
}

/* The top of sloped cell (gx, gz): its two triangles, textured like the flat
 * tops (one repeat per cell, laid in world X/Z) with perspective-correct
 * textured triangles, each with its own light and fog level. */
static void r_grid_slope(r_ctx *c, int gx, int gz, const e_cell *cell)
{
    const e_slope *s = e_world_slope_at(c->w, gx, gz);
    const e_material *m = &c->data->materials[cell->ground];
    e_fx x0 = (e_fx)gx << E_CELL_SHIFT, z0 = (e_fx)gz << E_CELL_SHIFT;
    e_fx lo = (e_fx)s->h[0], hi = lo;
    r_pv p[4];
    e_uv uv[2][3];
    r_attr at;
    int k, tex = m->texture != E_NO_TEXTURE;
    int16_t span = 0;

    for (k = 1; k < 4; k++) {
        lo = e_fxmin(lo, (e_fx)s->h[k]);
        hi = e_fxmax(hi, (e_fx)s->h[k]);
    }
    if (!e_view_box_visible(&c->view, e_v3(x0, lo * E_HEIGHT_STEP, z0),
                            e_v3(x0 + E_CELL_SIZE, hi * E_HEIGHT_STEP, z0 + E_CELL_SIZE)))
        return;
    r_pv_world(c, &p[E_SLOPE_NW], x0, (e_fx)s->h[E_SLOPE_NW] * E_HEIGHT_STEP, z0);
    r_pv_world(c, &p[E_SLOPE_NE], x0 + E_CELL_SIZE, (e_fx)s->h[E_SLOPE_NE] * E_HEIGHT_STEP, z0);
    r_pv_world(c, &p[E_SLOPE_SW], x0, (e_fx)s->h[E_SLOPE_SW] * E_HEIGHT_STEP, z0 + E_CELL_SIZE);
    r_pv_world(c, &p[E_SLOPE_SE], x0 + E_CELL_SIZE, (e_fx)s->h[E_SLOPE_SE] * E_HEIGHT_STEP,
               z0 + E_CELL_SIZE);
    if (tex) span = (int16_t)(1 << (c->data->textures[m->texture].log2w + E_UV_SHIFT));
    /* Counter-clockwise from above: NW, SE, NE and NW, SW, SE. */
    uv[0][0].u = 0;    uv[0][0].v = 0;
    uv[0][1].u = span; uv[0][1].v = span;
    uv[0][2].u = span; uv[0][2].v = 0;
    uv[1][0].u = 0;    uv[1][0].v = 0;
    uv[1][1].u = 0;    uv[1][1].v = span;
    uv[1][2].u = span; uv[1][2].v = span;
    at.mat = cell->ground;
    at.plane = R_NO_PLANE;
    at.cull = 1;
    at.kind = tex ? R_TEX : R_FLAT;
    for (k = 0; k < 2; k++) {
        r_pv *a = &p[E_SLOPE_NW];
        r_pv *b = k == 0 ? &p[E_SLOPE_SE] : &p[E_SLOPE_SW];
        r_pv *d = k == 0 ? &p[E_SLOPE_NE] : &p[E_SLOPE_SE];
        at.light = r_light_level(m, s->light[k]);
        at.fog = r_fog_level(c->r, m, r_mean_z(a, b, d));
        at.uv = tex ? uv[k] : NULL;
        r_emit(c, a, b, d, &at);
    }
}

/* All the grid surfaces of chunk (ccx, ccz). */
static void r_grid_chunk(r_ctx *c, int ccx, int ccz)
{
    const e_world *w = c->w;
    const e_view *v = &c->view;
    int gx0 = ccx * E_CHUNK_CELLS, gz0 = ccz * E_CHUNK_CELLS;
    const e_cell *rowp = r_row(w, ccx, gz0 - 1);
    const e_cell *row = r_row(w, ccx, gz0);
    uint32_t mp = r_row_breaks(rowp), mc = r_row_breaks(row), mn;
    int z;

    for (z = 0; z < E_CHUNK_CELLS; z++) {
        int gz = gz0 + z;
        const e_cell *rown = r_row(w, ccx, gz + 1);
        const e_cell *roww = r_row(w, ccx - 1, gz);
        e_fx zl = (e_fx)gz << E_CELL_SHIFT;
        int a, b;
        mn = r_row_breaks(rown);
        if (row == NULL) break;

        /* Tops, one per run. An edge above a north or south side also gets the
         * vertices where that side is split (R_SIDE_SPLIT), so that the side's
         * top edge meets it without a T-junction. */
        {
            uint32_t hn = r_higher(row, rowp) & R_SIDE_SPLIT;
            uint32_t hs = r_higher(row, rown) & R_SIDE_SPLIT;
            for (a = 0; a < 16; a = b) {
                for (b = a + 1; !((mc >> b) & 1u); b++) {
                }
                if (row[a].flags & E_CELL_NO_FLOOR) continue;
                if (row[a].flags & E_CELL_SLOPED)
                    r_grid_slope(c, gx0 + a, gz, &row[a]);
                else
                    r_grid_top(c, gx0, gz, a, b, &row[a], mp | mc | hn, mn | mc | hs);
            }
        }

        /* Sides facing north or south, on the line between rows gz - 1, gz,
         * one quad per piece of at most R_SIDE_PIECE cells: each piece gets its
         * own fog level (a long kerb would otherwise be fogged as a whole). */
        if (rowp != NULL) {
            uint32_t mu = mp | mc | R_SIDE_SPLIT;
            for (a = 0; a < 16; a = b) {
                const e_cell *ca, *cb;
                for (b = a + 1; !((mu >> b) & 1u); b++) {
                }
                ca = &rowp[a];
                cb = &row[a];
                if ((ca->flags | cb->flags) & E_CELL_SLOPED) {
                    /* a piece next to a sloped cell is a single cell */
                    e_fx a0, a1, b0, b1;
                    r_edge(w, ca, gx0 + a, gz - 1, R_EDGE_S, &a0, &a1);
                    r_edge(w, cb, gx0 + a, gz, R_EDGE_N, &b0, &b1);
                    r_grid_side_slope(c, (e_fx)(gx0 + a) << E_CELL_SHIFT, zl,
                                      (e_fx)(gx0 + a + 1) << E_CELL_SHIFT, zl, a0, a1, b0, b1,
                                      ca, cb, 1);
                    continue;
                }
                if (ca->height == cb->height) continue;
                if (ca->height > cb->height) {
                    /* north cell higher: the face looks south (+Z) */
                    if ((ca->flags & E_CELL_NO_FLOOR) || v->pos.z <= zl) continue;
                    r_grid_side(c, (e_fx)(gx0 + a) << E_CELL_SHIFT, zl,
                                (e_fx)(gx0 + b) << E_CELL_SHIFT, zl, e_cell_top(cb),
                                e_cell_top(ca), ca, 2);
                } else {
                    if ((cb->flags & E_CELL_NO_FLOOR) || v->pos.z >= zl) continue;
                    r_grid_side(c, (e_fx)(gx0 + b) << E_CELL_SHIFT, zl,
                                (e_fx)(gx0 + a) << E_CELL_SHIFT, zl, e_cell_top(ca),
                                e_cell_top(cb), cb, 3);
                }
            }
        }

        /* Sides facing east or west, at the run boundaries of row gz. */
        for (a = 0; a < 16; a++) {
            const e_cell *ca, *cb;
            e_fx xl;
            if (!((mc >> a) & 1u)) continue;
            if (a == 0) {
                if (roww == NULL) continue; /* map edge */
                ca = &roww[15];
            } else {
                ca = &row[a - 1];
            }
            cb = &row[a];
            xl = (e_fx)(gx0 + a) << E_CELL_SHIFT;
            if ((ca->flags | cb->flags) & E_CELL_SLOPED) {
                e_fx a0, a1, b0, b1;
                r_edge(w, ca, gx0 + a - 1, gz, R_EDGE_E, &a0, &a1);
                r_edge(w, cb, gx0 + a, gz, R_EDGE_W, &b0, &b1);
                r_grid_side_slope(c, xl, zl, xl, zl + E_CELL_SIZE, a0, a1, b0, b1, ca, cb, 0);
                continue;
            }
            if (ca->height == cb->height) continue;
            if (ca->height > cb->height) {
                /* west cell higher: the face looks east (+X) */
                if ((ca->flags & E_CELL_NO_FLOOR) || v->pos.x <= xl) continue;
                r_grid_side(c, xl, zl + E_CELL_SIZE, xl, zl, e_cell_top(cb), e_cell_top(ca),
                            ca, 0);
            } else {
                if ((cb->flags & E_CELL_NO_FLOOR) || v->pos.x >= xl) continue;
                r_grid_side(c, xl, zl, xl, zl + E_CELL_SIZE, e_cell_top(ca), e_cell_top(cb),
                            cb, 1);
            }
        }

        rowp = row;
        row = rown;
        mp = mc;
        mc = mn;
    }
}

/* ------------------------------------------------------------------------- */
/* Meshes                                                                    */
/* ------------------------------------------------------------------------- */

/* Mesh m at pos turned by yaw. Every face gets the fog level of depth zfog:
 * one level per instance, so that the faces of a box do not show a patchwork
 * of levels (horizontal faces still get theirs per row). */
static void r_mesh(r_ctx *c, const e_mesh *m, e_vec3 pos, e_angle yaw, e_angle pitch,
                   e_angle roll, const e_mat3 *rot, e_fx zfog, int skirt)
{
    const e_game_data *d = c->data;
    int tilted = pitch != 0 || roll != 0 || rot != NULL;
    e_mat3 ry = rot != NULL ? *rot
                : tilted    ? e_mat3_yaw_pitch_roll(yaw, pitch, roll)
                            : e_mat3_rot_y(yaw);
    e_mat3 mv = e_mat3_mul(&c->view.rot, &ry);
    e_vec3 t = e_view_from_world(&c->view, pos);
    e_fx sy = ry.m[0][2], cy = ry.m[0][0];
    size_t mark = e_arena_mark(c->frame);
    r_pv *pv = E_ARENA_NEW(c->frame, r_pv, m->nverts);
    uint32_t i;

    if (pv == NULL) {
        c->submitted += m->nfaces;
        c->dropped += m->nfaces;
        return;
    }
    for (i = 0; i < m->nverts; i++) {
        const e_vtx16 *q = &m->verts[i];
        e_vec3 p = e_v3(E_VTX_TO_FX(q->x), E_VTX_TO_FX(q->y), E_VTX_TO_FX(q->z));
        if (skirt && q->y <= m->bbox_min.y) p.y -= R_SKIRT;
        pv[i].p = e_vec3_add(e_mat3_mul_vec(&mv, p), t);
        pv[i].idx = R_IDX_UNSET;
    }
    c->transformed += m->nverts;

    for (i = 0; i < m->nfaces; i++) {
        const e_face *f = &m->faces[i];
        const e_material *mat = &d->materials[f->material];
        r_pv *a = &pv[f->v[0]], *b = &pv[f->v[1]], *e = &pv[f->v[2]];
        uint8_t light = f->light;
        r_attr at;

        if (tilted) {
            /* Rotate the normal by the whole orientation and relight it. */
            e_vec3 n = e_mat3_mul_vec(&ry, e_v3((e_fx)f->n[0] * 516, (e_fx)f->n[1] * 516,
                                                (e_fx)f->n[2] * 516));
            light = r_light(d, n.x, n.y, n.z);
        } else if (yaw != 0) {
            /* Rotate the normal by Ry(yaw) and relight it. */
            e_fx nx = (e_fx)f->n[0] * 516, ny = (e_fx)f->n[1] * 516, nz = (e_fx)f->n[2] * 516;
            light = r_light(d, e_fxmul(cy, nx) + e_fxmul(sy, nz), ny,
                            e_fxmul(cy, nz) - e_fxmul(sy, nx));
        }
        if ((f->flags & E_FACE_HORIZONTAL) && !tilted) {
            r_floor_attr(c, &at, f->material, light,
                         pos.y + E_VTX_TO_FX(m->verts[f->v[0]].y), zfog);
        } else {
            at.mat = f->material;
            at.light = r_light_level(mat, light);
            at.fog = r_fog_level(c->r, mat, zfog);
            at.plane = R_NO_PLANE;
            if (mat->texture != E_NO_TEXTURE && m->uvs != NULL) {
                at.kind = R_TEX;
                at.uv = &m->uvs[3 * i];
            } else {
                at.kind = R_FLAT;
                at.uv = NULL;
            }
        }
        at.cull = !(f->flags & E_FACE_DOUBLE_SIDED);
        r_emit(c, a, b, e, &at);
    }
    e_arena_reset_to(c->frame, mark);
}

/* Faces of a box, counter-clockwise from outside, over the corners
 * 0 (x0,y0,z0) 1 (x1,y0,z0) 2 (x1,y0,z1) 3 (x0,y0,z1) and 4..7 the same at y1.
 * No bottom. */
static const uint8_t r_box_faces[10][3] = {
    { 7, 6, 5 }, { 7, 5, 4 },   /* top, +Y */
    { 2, 1, 5 }, { 2, 5, 6 },   /* +X */
    { 0, 3, 7 }, { 0, 7, 4 },   /* -X */
    { 3, 2, 6 }, { 3, 6, 7 },   /* +Z */
    { 1, 0, 4 }, { 1, 4, 5 },   /* -Z */
};
static const int8_t r_box_normals[5][3] = {
    { 0, 127, 0 }, { 127, 0, 0 }, { -127, 0, 0 }, { 0, 0, 127 }, { 0, 0, -127 },
};

/* The impostor of mesh m: a box of its extents in material mat. */
static void r_impostor(r_ctx *c, const e_mesh *m, uint8_t mat, e_vec3 pos, e_angle yaw,
                       e_angle pitch, e_angle roll, e_fx zfog, int skirt)
{
    e_vtx16 vt[8];
    e_face fc[10];
    e_mesh box;
    int k;
    for (k = 0; k < 8; k++) {
        vt[k].x = (k == 1 || k == 2 || k == 5 || k == 6) ? m->bbox_max.x : m->bbox_min.x;
        vt[k].y = k >= 4 ? m->bbox_max.y : m->bbox_min.y;
        vt[k].z = (k == 2 || k == 3 || k == 6 || k == 7) ? m->bbox_max.z : m->bbox_min.z;
    }
    for (k = 0; k < 10; k++) {
        const int8_t *n = r_box_normals[k >> 1];
        fc[k].v[0] = r_box_faces[k][0];
        fc[k].v[1] = r_box_faces[k][1];
        fc[k].v[2] = r_box_faces[k][2];
        fc[k].material = mat;
        fc[k].n[0] = n[0];
        fc[k].n[1] = n[1];
        fc[k].n[2] = n[2];
        fc[k].light = r_light(c->data, (e_fx)n[0] * 516, (e_fx)n[1] * 516, (e_fx)n[2] * 516);
        fc[k].flags = k < 2 ? E_FACE_HORIZONTAL : 0;
    }
    memset(&box, 0, sizeof(box));
    box.verts = vt;
    box.faces = fc;
    box.nverts = 8;
    box.nfaces = 10;
    box.bbox_min = m->bbox_min;
    r_mesh(c, &box, pos, yaw, pitch, roll, NULL, zfog, skirt);
}

/* ------------------------------------------------------------------------- */
/* Culling                                                                   */
/* ------------------------------------------------------------------------- */

/* Culls and picks the LOD of an instance. zmin: a lower bound of the depth of
 * any on-screen point of its chunk (0 for a dynamic object). */
static void r_cull_instance(r_ctx *c, uint16_t prefab, e_vec3 pos, e_angle yaw, e_angle pitch,
                            e_angle roll, int anim, e_fx time, int skirt, e_fx zmin)
{
    const e_prefab *pf;
    const e_mesh *m0;
    const e_vec3 *f = &c->view.fwd;
    e_vec3 ctr;
    e_fx sy, cy, dist, fx, fz, radius;
    int tilted = pitch != 0 || roll != 0;
    r_inst *ri;

    if (prefab >= c->data->nprefabs) return;
    pf = &c->data->prefabs[prefab];
    m0 = pf->mesh[E_LOD_FULL];
    if (m0 == NULL) return;
    sy = e_sin(yaw);
    cy = e_cos(yaw);
    /* Posed limbs and sprites reach past the sphere of the mesh at rest. */
    radius = m0->radius;
    if (anim >= 0 || pf->impostor != NULL) radius += radius >> 1;
    ctr = e_v3(E_VTX_TO_FX(m0->center.x), E_VTX_TO_FX(m0->center.y), E_VTX_TO_FX(m0->center.z));
    if (tilted) {
        /* Tilted: the sphere's centre turns with the whole orientation, and the
         * LOD and fog depth is the sphere's nearest depth (conservative). */
        e_mat3 rot = e_mat3_yaw_pitch_roll(yaw, pitch, roll);
        ctr = e_vec3_add(pos, e_mat3_mul_vec(&rot, ctr));
        if (!e_view_sphere_visible(&c->view, ctr, radius)) return;
        dist = e_fxmax(e_vec3_dot(e_vec3_sub(ctr, c->view.pos), *f) - m0->radius, zmin);
        goto keep;
    }
    ctr = e_v3(pos.x + e_fxmul(cy, ctr.x) + e_fxmul(sy, ctr.z), pos.y + ctr.y,
               pos.z + e_fxmul(cy, ctr.z) - e_fxmul(sy, ctr.x));
    if (!e_view_sphere_visible(&c->view, ctr, radius)) return;
    /* LOD and fog depth (e_assets.h): the smallest view depth of the mesh's
     * bounding box, at least zmin. The box corner nearest along the view axis
     * is found per axis: in mesh space the view axis is (fx, fwd.y, fz). Since
     * the instance is dropped only once this depth reaches the last LOD
     * distance (the draw distance, full fog), it never pops out. */
    fx = e_fxmul(cy, f->x) - e_fxmul(sy, f->z);
    fz = e_fxmul(sy, f->x) + e_fxmul(cy, f->z);
    dist = e_vec3_dot(e_vec3_sub(pos, c->view.pos), *f) +
           e_fxmin(e_fxmul(E_VTX_TO_FX(m0->bbox_min.x), fx), e_fxmul(E_VTX_TO_FX(m0->bbox_max.x), fx)) +
           e_fxmin(e_fxmul(E_VTX_TO_FX(m0->bbox_min.y), f->y),
                   e_fxmul(E_VTX_TO_FX(m0->bbox_max.y), f->y)) +
           e_fxmin(e_fxmul(E_VTX_TO_FX(m0->bbox_min.z), fz), e_fxmul(E_VTX_TO_FX(m0->bbox_max.z), fz));
    dist = e_fxmax(dist, zmin);
keep:
    if (c->ninst >= c->icap) {
        c->dropped++;
        return;
    }
    ri = &c->inst[c->ninst];
    ri->pos = pos;
    ri->zfog = dist;
    ri->time = time;
    ri->yaw = yaw;
    ri->pitch = pitch;
    ri->roll = roll;
    ri->aux = 0;
    ri->kind = R_INST_MESH;
    ri->mat = pf->impostor_material;
    ri->mirror = 0;
    ri->skirt = (uint8_t)skirt;
    ri->u.mesh = m0;
    if (dist < pf->lod_dist[E_LOD_FULL]) {
        const e_character *ch = pf->character;
        if (ch != NULL && anim >= 0 && anim < ch->nanims && !tilted &&
            ch->nparts <= E_CHARACTER_MAX_PARTS) {
            ri->kind = R_INST_PARTS;
            ri->u.character = ch;
            ri->aux = (uint16_t)anim;
        }
    } else if (pf->mesh[E_LOD_BOX] != NULL && dist < pf->lod_dist[E_LOD_BOX]) {
        ri->u.mesh = pf->mesh[E_LOD_BOX];
    } else if (dist < pf->lod_dist[E_LOD_IMPOSTOR]) {
        if (pf->impostor != NULL && !tilted) {
            int mirror;
            ri->kind = R_INST_SPRITE;
            ri->aux = e_anim_sprite_cell(pf->impostor, pf->character, anim, time, pos, yaw,
                                         c->view.pos, &mirror);
            ri->mirror = (uint8_t)mirror;
            ri->u.sprite = pf->impostor;
        } else {
            ri->kind = R_INST_BOX;
        }
    } else {
        return;
    }
    c->ninst++;
}

/* A character at the full level: its parts posed and drawn one by one, with
 * the character's fog level. */
static void r_parts(r_ctx *c, const r_inst *ri)
{
    const e_character *ch = ri->u.character;
    e_mat3 rot[E_CHARACTER_MAX_PARTS];
    e_vec3 joint[E_CHARACTER_MAX_PARTS];
    int i;
    e_anim_pose(ch, ri->aux, ri->time, ri->pos, ri->yaw, rot, joint);
    for (i = 0; i < ch->nparts; i++)
        r_mesh(c, ch->parts[i].mesh, joint[i], 0, 0, 0, &rot[i], ri->zfog, 0);
}

/* An impostor sprite: an upright quad through the object's origin,
 * facing the camera (its right is the camera's right, horizontal since the
 * camera has no roll), textured with the sprite's atlas cell (half a texel
 * inside it, so that no neighbour bleeds in), one fog level at its centre's
 * depth. */
static void r_sprite(r_ctx *c, const r_inst *ri)
{
    const e_impostor *im = ri->u.sprite;
    const e_material *m = &c->data->materials[im->material];
    e_vec3 right = e_v3(c->view.rot.m[0][0], 0, c->view.rot.m[0][2]);
    e_fx hw = im->width >> 1;
    e_vec3 b = e_v3(ri->pos.x, ri->pos.y + im->bottom, ri->pos.z);
    e_vec3 ctr = e_v3(b.x, b.y + (im->height >> 1), b.z);
    e_vec3 side = e_vec3_scale(right, hw);
    r_pv p[4];
    e_uv uv[2][3];
    r_attr at;
    int16_t u0, u1, v0, v1;
    int col = ri->aux % im->cols, row = ri->aux / im->cols;
    const int16_t half = 1 << (E_UV_SHIFT - 1);

    u0 = (int16_t)(((col * im->sprite_w) << E_UV_SHIFT) + half);
    u1 = (int16_t)((((col + 1) * im->sprite_w) << E_UV_SHIFT) - half);
    v0 = (int16_t)(((row * im->sprite_h) << E_UV_SHIFT) + half);
    v1 = (int16_t)((((row + 1) * im->sprite_h) << E_UV_SHIFT) - half);
    if (ri->mirror) {
        int16_t t = u0;
        u0 = u1;
        u1 = t;
    }
    r_pv_world(c, &p[0], b.x - side.x, b.y, b.z - side.z);
    r_pv_world(c, &p[1], b.x + side.x, b.y, b.z + side.z);
    r_pv_world(c, &p[2], b.x + side.x, b.y + im->height, b.z + side.z);
    r_pv_world(c, &p[3], b.x - side.x, b.y + im->height, b.z - side.z);
    uv[0][0].u = u0; uv[0][0].v = v1;
    uv[0][1].u = u1; uv[0][1].v = v1;
    uv[0][2].u = u1; uv[0][2].v = v0;
    uv[1][0].u = u0; uv[1][0].v = v1;
    uv[1][1].u = u1; uv[1][1].v = v0;
    uv[1][2].u = u0; uv[1][2].v = v0;
    at.kind = m->texture != E_NO_TEXTURE ? R_TEX : R_FLAT;
    at.mat = im->material;
    at.light = r_light_level(m, 255);
    at.fog = r_fog_level(c->r, m, e_vec3_dot(e_vec3_sub(ctr, c->view.pos), c->view.fwd));
    at.plane = R_NO_PLANE;
    at.cull = 0;
    at.uv = uv[0];
    r_emit(c, &p[0], &p[1], &p[2], &at);
    at.uv = uv[1];
    r_emit(c, &p[0], &p[2], &p[3], &at);
}

/* The PVS mask of the camera (e_assets.h), or all ones when the PVS does not
 * apply: disabled, camera outside the map or above E_PVS_EYE_MAX, no PVS. */
static uint32_t r_pvs_mask(const e_renderer *r, const e_world *w, e_vec3 p)
{
    const e_chunk *ch;
    int gx, gz, level;
    if (!r->use_pvs || p.y > E_PVS_EYE_MAX || p.x < 0 || p.z < 0 || p.x >= w->size_x ||
        p.z >= w->size_z)
        return 0xFFFFFFFFu;
    gx = (int)(p.x >> E_CELL_SHIFT);
    gz = (int)(p.z >> E_CELL_SHIFT);
    ch = &w->data->chunks[(gz >> 4) * w->chunks_w + (gx >> 4)];
    if (ch->pvs == NULL || ch->npvs != E_PVS_MASKS) return 0xFFFFFFFFu;
    level = p.y > E_PVS_EYE_LOW;
    return ch->pvs[(level * E_PVS_REGIONS_SIDE + (gz & 15) / E_PVS_REGION_CELLS) *
                       E_PVS_REGIONS_SIDE +
                   (gx & 15) / E_PVS_REGION_CELLS];
}

/* ------------------------------------------------------------------------- */
/* Bands                                                                     */
/* ------------------------------------------------------------------------- */

/* How a kept triangle is filled. */
enum { R_FILL_FLAT, R_FILL_TEX, R_FILL_FLOOR };

/* Allocates n bytes of the frame arena for the setup cache, or NULL when it
 * has not that much room: the cache is optional, so a full arena must not
 * reach the overflow hook (which asserts in debug builds). */
static void *r_cache_alloc(e_arena *a, size_t n)
{
    if (e_arena_remaining(a) < n + E_MEM_ALIGN) return NULL;
    return e_arena_alloc(a, n);
}

/* A recycled setup slot of the cache: the slot of a triangle whose last band
 * is drawn goes back to a free list, so the cache holds at most the
 * triangles that cross a band boundary at the same time. */
typedef struct r_slot {
    struct r_slot *next;
} r_slot;

/* A setup slot (an e_rtri, or the t of an e_rtri_tex when tex), or NULL. */
static e_rtri *r_slot_get(r_ctx *c, int tex)
{
    void **head = tex ? &c->free_tex : &c->free_flat;
    r_slot *s = (r_slot *)*head;
    if (s != NULL) {
        *head = s->next;
        return (e_rtri *)(void *)s;
    }
    if (tex) {
        e_rtri_tex *x = (e_rtri_tex *)r_cache_alloc(c->frame, sizeof(e_rtri_tex));
        return x != NULL ? &x->t : NULL;
    }
    return (e_rtri *)r_cache_alloc(c->frame, sizeof(e_rtri));
}

static void r_slot_put(r_ctx *c, e_rtri *q, int tex)
{
    void **head = tex ? &c->free_tex : &c->free_flat;
    r_slot *s = (r_slot *)(void *)q;
    s->next = (r_slot *)*head;
    *head = s;
}

/* Fills triangle t into band b with one colour row: from its prepared setup
 * p, or with e_raster_tri_* when p is NULL (E_RASTER_PATH_LEGACY). */
static void r_fill(const e_band *b, const e_rtri *p, int fill, const e_rvert *v0,
                   const e_rvert *v1, const e_rvert *v2, const e_floor *f,
                   const e_texture *tex, const e_color *lut, e_color col)
{
    if (p != NULL) {
        if (fill == R_FILL_TEX)
            e_raster_draw_tex(b, (const e_rtri_tex *)p, tex, lut);
        else if (fill == R_FILL_FLOOR)
            e_raster_draw_floor(b, p, f, tex, lut);
        else
            e_raster_draw_flat(b, p, col);
    } else {
        if (fill == R_FILL_TEX)
            e_raster_tri_tex(b, v0, v1, v2, tex, lut);
        else if (fill == R_FILL_FLOOR)
            e_raster_tri_floor(b, v0, v1, v2, f, tex, lut);
        else
            e_raster_tri_flat(b, v0, v1, v2, col);
    }
}

/*
 * Draws kept triangle ti into band b, number `band`.
 * Setup (task T10): the triangle's band-independent setup (e_raster_prep*) is
 * made at the first band that draws it, and used for all its fog slices
 * there. When the triangle spans more bands, the setup goes to a cache slot
 * (frame arena) that the next bands reuse and that is recycled after its
 * last band; otherwise, or when the arena is full, it lives on the stack for
 * this draw only (the next band then prepares it again: slower, same
 * pixels, nothing dropped).
 */
static void r_draw(r_ctx *c, const e_band *b, int band, uint32_t ti)
{
    const e_game_data *d = c->data;
    const r_tri *t = &c->tris[ti];
    const e_material *mat = &d->materials[t->mat];
    const e_rvert *v0 = &c->verts[t->v[0]], *v1 = &c->verts[t->v[1]], *v2 = &c->verts[t->v[2]];
    const e_texture *tex = NULL;
    const e_palette *pal;
    const r_plane *pl = NULL;
    const e_floor *f = NULL;
    const e_rtri *p = NULL;
    e_rtri_tex local;
    int fill, sliced = 0;

    switch (t->kind) {
    case R_TEX:
        tex = &d->textures[mat->texture];
        pal = &d->palettes[tex->palette];
        fill = R_FILL_TEX;
        break;
    case R_FLOOR:
        pl = &c->planes[t->plane];
        f = &pl->floor;
        if (mat->texture != E_NO_TEXTURE) tex = &d->textures[mat->texture];
        pal = &d->palettes[tex ? tex->palette : mat->palette];
        fill = tex ? R_FILL_FLOOR : R_FILL_FLAT;
        sliced = pl->sliced && !(mat->flags & E_MAT_NO_FOG);
        break;
    default:
        pal = &d->palettes[mat->palette];
        fill = R_FILL_FLAT;
        break;
    }

    if (c->path != E_RASTER_PATH_LEGACY) {
        e_rtri *q = c->cache != NULL ? c->cache[ti] : NULL;
        if (q == NULL) {
            if (c->cache != NULL && band < (t->bands >> 4)) {
                q = r_slot_get(c, fill == R_FILL_TEX);
                c->cache[ti] = q;
            }
            if (q == NULL) q = &local.t;
            if (fill == R_FILL_TEX)
                (void)e_raster_prep_tex((e_rtri_tex *)q, v0, v1, v2);
            else
                (void)e_raster_prep(q, v0, v1, v2,
                                    fill == R_FILL_FLAT ? E_RPREP_FLAT : E_RPREP_EDGES);
        }
        p = q;
    }

    if (!sliced) {
        const e_color *lut = e_palette_row(pal, t->fog, t->light);
        r_fill(b, p, fill, v0, v1, v2, f, tex, lut, lut[mat->color]);
    } else {
        /* A floor below the camera: one draw per fog slice, into a sub-band
         * limited to the slice's rows (pixel-exact whatever the split). */
        int32_t ymin = v0->y, ymax = v0->y, ra, rb;
        int lv;
        if (v1->y < ymin) ymin = v1->y;
        if (v1->y > ymax) ymax = v1->y;
        if (v2->y < ymin) ymin = v2->y;
        if (v2->y > ymax) ymax = v2->y;
        ra = (ymin + 7) >> 4;
        rb = (ymax + 7) >> 4;
        if (ra < b->y0) ra = b->y0;
        if (rb > b->y0 + b->h) rb = b->y0 + b->h;
        for (lv = E_FOG_LEVELS - 1; lv >= 0 && ra < rb; lv--) {
            int32_t lo = pl->rows[lv + 1] > ra ? pl->rows[lv + 1] : ra;
            int32_t hi = pl->rows[lv] < rb ? pl->rows[lv] : rb;
            e_band sb;
            const e_color *lut;
            if (lo >= hi) continue;
            sb.color = b->color + (size_t)(lo - b->y0) * (size_t)b->stride;
            sb.depth = b->depth + (size_t)(lo - b->y0) * E_SCREEN_W;
            sb.y0 = lo;
            sb.h = hi - lo;
            sb.stride = b->stride;
            lut = e_palette_row(pal, (unsigned)lv, t->light);
            r_fill(&sb, p, fill, v0, v1, v2, f, tex, lut, lut[mat->color]);
        }
    }
    if (c->cache != NULL && c->cache[ti] != NULL && band == (t->bands >> 4)) {
        r_slot_put(c, c->cache[ti], fill == R_FILL_TEX);
        c->cache[ti] = NULL;
    }
}

/* ------------------------------------------------------------------------- */
/* The frame                                                                 */
/* ------------------------------------------------------------------------- */

void e_renderer_frame(e_renderer *r, const e_camera *cam, e_world *w, e_arena *frame,
                      e_target_fn target, e_present_fn present, void *user, e_stats *st)
{
    r_ctx c;
    uint32_t t0, t1, t2, raster_us = 0, present_us = 0, i;
    uint32_t count[E_BAND_COUNT], start[E_BAND_COUNT];
    uint16_t *bins;
    int band;

    t0 = e_platform_time_us();
    memset(&c, 0, sizeof(c));
    c.r = r;
    c.data = r->data;
    c.w = w;
    c.frame = frame;
    c.path = r->raster_path;
    e_view_setup(&c.view, cam);

    c.inst = E_ARENA_NEW(frame, r_inst, E_MAX_INSTANCES_VISIBLE);
    c.verts = E_ARENA_NEW(frame, e_rvert, E_MAX_VERTS);
    c.tris = E_ARENA_NEW(frame, r_tri, E_MAX_TRIS);
    c.planes = E_ARENA_NEW(frame, r_plane, E_RENDER_MAX_PLANES);
    if (c.inst && c.verts && c.tris && c.planes) {
        c.icap = E_MAX_INSTANCES_VISIBLE;
        c.vcap = E_MAX_VERTS;
        c.tcap = E_MAX_TRIS;
        c.pcap = E_RENDER_MAX_PLANES;
    }

    /* ---- 1. Cull ---- */
    {
        uint8_t visible[E_MAX_ACTIVE_CHUNKS];
        uint32_t n, mask = r_pvs_mask(r, w, cam->pos);
        int ccx = (int)(cam->pos.x >> E_CHUNK_SHIFT), ccz = (int)(cam->pos.z >> E_CHUNK_SHIFT);
        r->pvs_culled = 0;
        e_world_update_active(w, cam->pos.x, cam->pos.z);
        n = e_world_active_count(w);
        for (i = 0; i < n; i++) {
            int cx, cz;
            const e_chunk *ch = e_world_active_chunk(w, i, &cx, &cz);
            e_fx ox = (e_fx)cx << E_CHUNK_SHIFT, oz = (e_fx)cz << E_CHUNK_SHIFT;
            uint32_t k;
            int bit = (cz - ccz + E_ACTIVE_CHUNKS_SIDE / 2) * E_ACTIVE_CHUNKS_SIDE +
                      (cx - ccx + E_ACTIVE_CHUNKS_SIDE / 2);
            visible[i] = (uint8_t)e_view_box_visible(
                &c.view,
                e_v3(ox + E_VTX_TO_FX(ch->bbox_min.x), E_VTX_TO_FX(ch->bbox_min.y),
                     oz + E_VTX_TO_FX(ch->bbox_min.z)),
                e_v3(ox + E_VTX_TO_FX(ch->bbox_max.x), E_VTX_TO_FX(ch->bbox_max.y),
                     oz + E_VTX_TO_FX(ch->bbox_max.z)));
            if (!visible[i]) continue;
            /* The mask (when there is one) covers exactly the window centred on
             * the camera's chunk, which is the active set inside the map. */
            if (mask != 0xFFFFFFFFu && !((mask >> bit) & 1u)) {
                visible[i] = 0;
                r->pvs_culled++;
                continue;
            }
            c.chunks++;
            {
                /* Every on-screen point of the chunk is at least this deep: 9/11
                 * of the camera's Chebyshev distance to the chunk square. Once
                 * the chunk leaves the window (32 m) it is 26 m: full fog. */
                e_fx dx = e_fxmax(0, e_fxmax(ox - cam->pos.x, cam->pos.x - (ox + E_CHUNK_SIZE)));
                e_fx dz = e_fxmax(0, e_fxmax(oz - cam->pos.z, cam->pos.z - (oz + E_CHUNK_SIZE)));
                e_fx zmin = e_fxmul(e_fxmax(dx, dz), R_DEPTH_PER_DISTANCE);
                for (k = 0; k < ch->ninstances; k++) {
                    const e_instance *in = &ch->instances[k];
                    r_cull_instance(&c, in->prefab,
                                    e_v3(ox + E_VTX_TO_FX(in->x), E_VTX_TO_FX(in->y),
                                         oz + E_VTX_TO_FX(in->z)),
                                    in->yaw, in->pitch, in->roll, -1, 0, 1, zmin);
                }
            }
        }
        for (i = 0; i < r->ndynamic; i++) {
            const e_dynamic *dy = &r->dynamic[i];
            r_cull_instance(&c, dy->prefab, dy->pos, dy->yaw, dy->pitch, dy->roll, dy->anim,
                            dy->time, 0, 0);
        }
        t1 = e_platform_time_us();

        /* ---- 2. Transform ---- */
        for (i = 0; i < n; i++) {
            int cx = 0, cz = 0;   /* set by e_world_active_chunk (GCC cannot see it) */
            if (!visible[i]) continue;
            (void)e_world_active_chunk(w, i, &cx, &cz);
            r_grid_chunk(&c, cx, cz);
        }
    }
    for (i = 0; i < c.ninst; i++) {
        const r_inst *ri = &c.inst[i];
        switch (ri->kind) {
        case R_INST_SPRITE:
            r_sprite(&c, ri);
            break;
        case R_INST_PARTS:
            r_parts(&c, ri);
            break;
        case R_INST_BOX:
            r_impostor(&c, ri->u.mesh, ri->mat, ri->pos, ri->yaw, ri->pitch, ri->roll, ri->zfog,
                       ri->skirt);
            break;
        default:
            r_mesh(&c, ri->u.mesh, ri->pos, ri->yaw, ri->pitch, ri->roll, NULL, ri->zfog,
                   ri->skirt);
            break;
        }
    }

    /* Binning: counting sort of the triangles by band. */
    memset(count, 0, sizeof(count));
    for (i = 0; i < c.ntris; i++) {
        int b0 = c.tris[i].bands & 15, b1 = c.tris[i].bands >> 4;
        for (band = b0; band <= b1; band++) count[band]++;
    }
    bins = E_ARENA_NEW(frame, uint16_t, c.nbin > 0 ? c.nbin : 1);
    {
        uint32_t s = 0;
        for (band = 0; band < E_BAND_COUNT; band++) {
            start[band] = s;
            s += count[band];
        }
    }
    if (bins != NULL) {
        uint32_t fill[E_BAND_COUNT];
        memcpy(fill, start, sizeof(fill));
        for (i = 0; i < c.ntris; i++) {
            int b0 = c.tris[i].bands & 15, b1 = c.tris[i].bands >> 4;
            for (band = b0; band <= b1; band++) bins[fill[band]++] = (uint16_t)i;
        }
    } else {
        memset(count, 0, sizeof(count));
    }
    /* The setup cache: one pointer per triangle, filled lazily (r_draw). */
    if (c.path == E_RASTER_PATH_CACHED && c.ntris > 0) {
        c.cache = (e_rtri **)r_cache_alloc(frame, sizeof(e_rtri *) * c.ntris);
        if (c.cache != NULL) memset(c.cache, 0, sizeof(e_rtri *) * c.ntris);
    }
    t2 = e_platform_time_us();

    /* ---- 3. Bands ---- */
    for (band = 0; band < E_BAND_COUNT; band++) {
        e_band b;
        uint32_t ta = e_platform_time_us(), tb, k;
        b.y0 = band * E_BAND_H;
        b.h = E_BAND_H;
        b.depth = r->band_depth;
        b.color = NULL;
        b.stride = E_SCREEN_W;
        if (target != NULL) {
            /* The platform's own memory for the band colour (e_render_to). */
            b.color = target(user, b.y0, E_BAND_H, &b.stride);
            E_ASSERT(b.color == NULL || b.stride >= E_SCREEN_W);
            if (b.stride < E_SCREEN_W) b.color = NULL;
            tb = e_platform_time_us();
            present_us += tb - ta;
            ta = tb;
        }
        if (b.color == NULL) {
            b.color = r->band_color;
            b.stride = E_SCREEN_W;
        }
        if (b.color != r->band_color) {
            /* Platform memory (often slow VRAM): write each colour pixel once, the
             * sky only where nothing was drawn (e_band_fill_sky). Same pixels. */
            e_band_clear_depth(&b);
            for (k = 0; k < count[band]; k++) r_draw(&c, &b, band, bins[start[band] + k]);
            e_band_fill_sky(&b, r->data->sky_color);
        } else {
            e_band_clear(&b, r->data->sky_color);
            for (k = 0; k < count[band]; k++) r_draw(&c, &b, band, bins[start[band] + k]);
        }
        e_overlay_draw(&r->overlay, r->data->font, &b);
        tb = e_platform_time_us();
        present(user, b.y0, E_BAND_H, b.color);
        raster_us += tb - ta;
        present_us += e_platform_time_us() - tb;
    }

    st->stage_us[E_STAGE_CULL] = t1 - t0;
    st->stage_us[E_STAGE_TRANSFORM] = t2 - t1;
    st->stage_us[E_STAGE_RASTER] = raster_us;
    st->stage_us[E_STAGE_PRESENT] = present_us;
    st->tris_submitted = c.submitted;
    st->tris_drawn = c.ntris;
    st->tris_dropped = c.dropped;
    st->verts_transformed = c.transformed;
    st->instances_drawn = c.ninst;
    st->chunks_drawn = c.chunks;
    st->verts_drawn = c.nverts;
    st->bin_entries = c.nbin;
    r->ndynamic = 0;
    e_overlay_clear(&r->overlay);
}
