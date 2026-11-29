/*
 * e_render_emit.h - the path of one triangle through stage 2: view-space
 * vertices in, kept screen triangles out (near clipping, projection,
 * backface and off-screen rejection, guard band, per-frame limits), and the
 * cache of the horizontal planes.
 *
 * A part of e_render_transform.c: static functions, included there only.
 */
#ifndef E_RENDER_EMIT_H
#define E_RENDER_EMIT_H

#include "e_render_internal.h"

#include <string.h>

/* Index of a pipeline vertex that has not been projected yet, and of one that
 * could not be (vertex buffer full). */
#define R_IDX_UNSET 0xFFFFu
#define R_IDX_FULL  0xFFFEu
/* e_render_plane.texw of an untextured plane. */
#define R_FLAT_TEXW 0xFFu

E_STATIC_ASSERT(E_MAX_VERTS < R_IDX_FULL, vertex_indices_leave_room_for_markers);

/* A vertex being transformed: view-space position, screen vertex once used. */
typedef struct r_pv {
    e_vec3   p;
    uint16_t idx;
} r_pv;

/* What a triangle is drawn with: the fields of e_render_tri, and how to emit
 * it. */
typedef struct r_attr {
    uint8_t kind, mat, light, fog, plane;
    uint8_t cull;      /* reject back faces */
    const e_uv *uv;    /* E_RENDER_TEX: the face's 3 e_uv, else NULL */
} r_attr;

/* ---- Vertices ------------------------------------------------------------ */

/* Starts a pipeline vertex at the world point (x, y, z). */
static E_INLINE void r_pv_world(e_render_frame *f, r_pv *pv, e_fx x, e_fx y, e_fx z)
{
    pv->p = e_mat3_mul_vec(&f->view.rot, e_v3(x - f->view.pos.x, y - f->view.pos.y,
                                              z - f->view.pos.z));
    pv->idx = R_IDX_UNSET;
    f->transformed++;
}

/* An e_uv coordinate (E_UV_SHIFT fractional bits) in 16.16 texels. */
static E_INLINE int32_t r_texel(int16_t c)
{
    return (int32_t)c * (1 << (16 - E_UV_SHIFT));
}

/* Projects a view-space point into a new screen vertex: its index, or
 * R_IDX_FULL when it cannot (buffer full, or behind the near plane). */
static uint16_t r_vert_new(e_render_frame *f, e_vec3 p, int32_t u, int32_t v)
{
    e_rvert *o;
    if (f->nverts >= f->vcap) return R_IDX_FULL;
    o = &f->verts[f->nverts];
    if (!e_view_project(&f->view, p, o)) return R_IDX_FULL;
    o->u = u;
    o->v = v;
    return (uint16_t)f->nverts++;
}

/* The screen vertex of an untextured pipeline vertex, projected on first use
 * and shared by the triangles that follow. */
static E_INLINE uint16_t r_vert_get(e_render_frame *f, r_pv *pv)
{
    if (pv->idx == R_IDX_UNSET) pv->idx = r_vert_new(f, pv->p, 0, 0);
    return pv->idx;
}

/* ---- Screen triangles ---------------------------------------------------- */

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
    if (e_raster_first_px(xmax) <= 0 || e_raster_first_px(xmin) >= E_SCREEN_W) return 0;
    r0 = e_raster_first_px(ymin);
    r1 = e_raster_first_px(ymax);
    if (r0 < 0) r0 = 0;
    if (r1 > E_SCREEN_H) r1 = E_SCREEN_H;
    if (r0 >= r1) return 0;
    *b0 = r0 / E_BAND_H;
    *b1 = (r1 - 1) / E_BAND_H;
    return 1;
}

/* Twice the signed area of a screen triangle: negative for a front face. */
static E_INLINE int64_t r_area2(const e_rvert *a, const e_rvert *b, const e_rvert *d)
{
    return (int64_t)(b->x - a->x) * (d->y - a->y) - (int64_t)(b->y - a->y) * (d->x - a->x);
}

/* Appends a triangle covering the bands [b0, b1] to the list, unless a limit
 * is reached. */
static void r_keep(e_render_frame *f, uint16_t i0, uint16_t i1, uint16_t i2, const r_attr *at,
                   int b0, int b1)
{
    e_render_tri *t;
    if (f->ntris >= f->tcap || f->nbin + (uint32_t)(b1 - b0 + 1) > E_MAX_BIN_ENTRIES) {
        f->dropped++;
        return;
    }
    f->nbin += (uint32_t)(b1 - b0 + 1);
    t = &f->tris[f->ntris++];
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
 * A triangle that reaches beyond the guard band: clipped once here rather than
 * in every band it touches. Its polygon is kept as the fan of
 * e_raster_clip_guard, in that order and with those vertex orders, which is
 * what e_raster_tri_* draws for the whole triangle (pixel-identical); the new
 * vertices are appended to the vertex buffer (the copies of the original ones
 * reuse their index). Each piece gets its own, tighter band range. The whole
 * triangle is kept or, past a limit, dropped as one.
 */
static void r_store_clipped(e_render_frame *f, uint16_t i0, uint16_t i1, uint16_t i2,
                            const r_attr *at)
{
    e_rvert poly[E_RASTER_CLIP_MAX];
    uint16_t idx[E_RASTER_CLIP_MAX], src[3];
    int8_t band0[E_RASTER_CLIP_MAX], band1[E_RASTER_CLIP_MAX];  /* of piece k */
    uint8_t used[E_RASTER_CLIP_MAX];   /* vertex k belongs to a kept piece */
    uint32_t nv = 0, nt = 0, nb = 0;   /* vertices, triangles, bin entries needed */
    int n, k, j;

    src[0] = i0;
    src[1] = i1;
    src[2] = i2;
    n = e_raster_clip_guard(&f->verts[i0], &f->verts[i1], &f->verts[i2], poly);
    /* The pieces of the fan that draw something. */
    memset(used, 0, sizeof(used));
    for (k = 1; k + 1 < n; k++) {
        int b0, b1;
        band0[k] = -1;
        band1[k] = -1;
        if (r_area2(&poly[0], &poly[k], &poly[k + 1]) == 0 ||
            !r_band_range(&poly[0], &poly[k], &poly[k + 1], &b0, &b1))
            continue;
        band0[k] = (int8_t)b0;
        band1[k] = (int8_t)b1;
        used[0] = used[k] = used[k + 1] = 1;
        nt++;
        nb += (uint32_t)(b1 - b0 + 1);
    }
    /* Their vertices: the original ones keep their index. */
    for (k = 0; k < n; k++) {
        idx[k] = R_IDX_UNSET;
        if (!used[k]) continue;
        for (j = 0; j < 3; j++) {
            if (r_rvert_eq(&poly[k], &f->verts[src[j]])) {
                idx[k] = src[j];
                break;
            }
        }
        nv += idx[k] == R_IDX_UNSET;
    }
    if (nt == 0) return;
    if (f->nverts + nv > f->vcap || f->ntris + nt > f->tcap || f->nbin + nb > E_MAX_BIN_ENTRIES) {
        f->dropped++;
        return;
    }
    for (k = 0; k < n; k++) {
        if (used[k] && idx[k] == R_IDX_UNSET) {
            idx[k] = (uint16_t)f->nverts;
            f->verts[f->nverts++] = poly[k];
        }
    }
    for (k = 1; k + 1 < n; k++) {
        if (band0[k] >= 0) r_keep(f, idx[0], idx[k], idx[k + 1], at, band0[k], band1[k]);
    }
}

/* Keeps one screen triangle: zero-area / backface (when `cull`) / off-screen
 * rejection, band range, guard band, limits. */
static void r_store(e_render_frame *f, uint16_t i0, uint16_t i1, uint16_t i2, const r_attr *at,
                    int cull)
{
    const e_rvert *a = &f->verts[i0], *b = &f->verts[i1], *d = &f->verts[i2];
    int64_t area = r_area2(a, b, d);
    int b0, b1;

    if (area == 0 || (cull && area > 0)) return; /* front faces have area < 0 */
    if (!r_band_range(a, b, d, &b0, &b1)) return;
    if (f->r->raster_path != E_RASTER_PATH_IMMEDIATE && !e_raster_in_guard(a, b, d)) {
        r_store_clipped(f, i0, i1, i2, at);
        return;
    }
    r_keep(f, i0, i1, i2, at, b0, b1);
}

/* One triangle in view space: near clipping, projection, store. */
static void r_emit(e_render_frame *f, r_pv *a, r_pv *b, r_pv *d, const r_attr *at)
{
    r_pv *pv[3];
    uint16_t idx[4];
    int inside = 0, n, k;

    pv[0] = a;
    pv[1] = b;
    pv[2] = d;
    f->submitted++;
    for (k = 0; k < 3; k++) inside += pv[k]->p.z >= E_NEAR;
    if (inside == 0) return;

    if (inside == 3) {
        for (k = 0; k < 3; k++) {
            if (at->uv != NULL)
                idx[k] = r_vert_new(f, pv[k]->p, r_texel(at->uv[k].u), r_texel(at->uv[k].v));
            else
                idx[k] = r_vert_get(f, pv[k]);
            if (idx[k] >= R_IDX_FULL) {
                f->dropped++;
                return;
            }
        }
        r_store(f, idx[0], idx[1], idx[2], at, at->cull);
        return;
    }

    {
        e_clipv in[3], out[4];
        for (k = 0; k < 3; k++) {
            in[k].p = pv[k]->p;
            in[k].u = at->uv ? r_texel(at->uv[k].u) : 0;
            in[k].v = at->uv ? r_texel(at->uv[k].v) : 0;
        }
        n = e_clip_near(in, out);
        if (n < 3) return;
        for (k = 0; k < n; k++) {
            idx[k] = r_vert_new(f, out[k].p, out[k].u, out[k].v);
            if (idx[k] >= R_IDX_FULL) {
                f->dropped++;
                return;
            }
        }
        if (at->cull) {
            /* Every vertex is in front now, so the projection keeps the
             * winding: cull on the polygon's signed area. */
            int64_t area = 0;
            for (k = 0; k < n; k++) {
                const e_rvert *p = &f->verts[idx[k]], *q = &f->verts[idx[k + 1 < n ? k + 1 : 0]];
                area += (int64_t)p->x * q->y - (int64_t)q->x * p->y;
            }
            if (area >= 0) return;
        }
        for (k = 1; k + 1 < n; k++) r_store(f, idx[0], idx[k], idx[k + 1], at, 0);
    }
}

/* ---- Horizontal planes --------------------------------------------------- */

/* The cached plane (y, texw), set up on first use; E_RENDER_NO_PLANE when the
 * cache is full. */
static uint8_t r_plane_get(e_render_frame *f, e_fx y, uint8_t texw)
{
    const e_view *v = &f->view;
    e_render_plane *pl;
    e_fx h;
    uint32_t i;
    int k;

    if (f->last_plane < f->nplanes) {
        pl = &f->planes[f->last_plane];
        if (pl->y == y && pl->texw == texw) return (uint8_t)f->last_plane;
    }
    for (i = 0; i < f->nplanes; i++) {
        if (f->planes[i].y == y && f->planes[i].texw == texw) {
            f->last_plane = i;
            return (uint8_t)i;
        }
    }
    if (f->nplanes >= f->pcap) return E_RENDER_NO_PLANE;

    pl = &f->planes[f->nplanes];
    memset(pl, 0, sizeof(*pl));
    pl->y = y;
    pl->texw = texw;
    h = e_fxsub_sat(v->pos.y, y);
    pl->sliced = h > 0;
    pl->rows[0] = INT32_MAX;
    pl->rows[E_FOG_LEVELS] = INT32_MIN;
    if (pl->sliced) {
        /* Row y (centre y + 0.5) sees the plane at depth Z = h / D(y), with
         * D(y) = up.y * (y + 0.5 - cy) / focal - fwd.y (e_raster_fill.c). The
         * rows at depth >= fog_z[k] are y + 0.5 <= Y_k with
         *     Y_k = cy + focal * (h / fog_z[k] + fwd.y) / up.y,
         * i.e. y < floor(Y_k + 0.5). up.y >= cos(E_CAMERA_PITCH_MAX) > 0. */
        for (k = 1; k < E_FOG_LEVELS; k++) {
            int64_t dk = ((int64_t)h << 16) / f->r->fog_z[k];               /* 16.16 */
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
    f->last_plane = f->nplanes;
    return (uint8_t)f->nplanes++;
}

/* Attributes of a horizontal face of material `mat` at height y, lit at
 * `light`; zmean gives the fog level when no plane is left (the whole triangle
 * then has one). Leaves at->cull to the caller. */
static void r_floor_attr(e_render_frame *f, r_attr *at, uint8_t mat, uint8_t light, e_fx y,
                         e_fx zmean)
{
    const e_material *m = &f->data->materials[mat];
    uint8_t texw = R_FLAT_TEXW;
    if (m->texture != E_NO_TEXTURE) texw = f->data->textures[m->texture].log2w;
    at->mat = mat;
    at->light = e_render_light_level(m, light);
    at->fog = e_render_fog_level(f->r, m, zmean);
    at->plane = r_plane_get(f, y, texw);
    at->kind = at->plane == E_RENDER_NO_PLANE ? E_RENDER_FLAT : E_RENDER_FLOOR;
    at->uv = NULL;
}

#endif /* E_RENDER_EMIT_H */
