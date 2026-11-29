/*
 * e_render_grid.h - the surfaces of the cell grid, generated from the cells of
 * a chunk: flat tops (one polygon per run of identical cells), vertical sides
 * where two neighbours differ in height, and the triangles of sloped cells.
 * The rules are described in e_rendering.h.
 *
 * A part of e_render_transform.c: static functions, included there only, after
 * e_render_emit.h.
 */
#ifndef E_RENDER_GRID_H
#define E_RENDER_GRID_H

#include "e_render_emit.h"

/* Rows are scanned as bit masks with one bit per cell (and one more for the
 * far edge of the chunk). */
E_STATIC_ASSERT(E_CHUNK_CELLS == 16, grid_masks_assume_16_cell_chunks);

/* North and south grid sides are cut into pieces of R_SIDE_PIECE cells (at
 * the chunk-local x multiple of it), the bits of R_SIDE_SPLIT. */
#define R_SIDE_PIECE 2
#define R_SIDE_SPLIT 0x5554u   /* bits 2, 4, ..., 14 */

/* The direction a side faces: the index into e_renderer.light_side. */
enum { R_FACING_POS_X = 0, R_FACING_NEG_X = 1, R_FACING_POS_Z = 2, R_FACING_NEG_Z = 3 };

/* ---- Rows of cells ------------------------------------------------------- */

/* The E_CHUNK_CELLS cells of map row gz inside chunk column ccx, or NULL off
 * the map. */
static const e_cell *r_row(const e_world *w, int ccx, int gz)
{
    const e_chunk *ch;
    if (ccx < 0 || ccx >= w->chunks_w || gz < 0 || gz >= w->cells_h) return NULL;
    ch = e_world_chunk_of_cell(w, ccx * E_CHUNK_CELLS, gz);
    if (ch->cells == NULL) return NULL; /* compressed chunks are not supported */
    return ch->cells + (gz & (E_CHUNK_CELLS - 1)) * E_CHUNK_CELLS;
}

/* What two neighbouring cells of a row must share to be drawn as one top. */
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
    for (i = 0; i < E_CHUNK_CELLS; i++) m |= (uint32_t)(row[i].height > other[i].height) << i;
    return m;
}

/* Run boundaries of a row: bit i set when a run starts at cell i (0..16);
 * bits 0 and 16 always (the chunk edges). A sloped cell is always a run of
 * its own. */
static uint32_t r_row_breaks(const e_cell *row)
{
    uint32_t m = 1u | (1u << E_CHUNK_CELLS);
    int i;
    if (row == NULL) return m;
    for (i = 1; i < E_CHUNK_CELLS; i++) {
        if (r_cell_key(&row[i - 1]) != r_cell_key(&row[i]) ||
            ((row[i - 1].flags | row[i].flags) & E_CELL_SLOPED))
            m |= 1u << i;
    }
    return m;
}

/* ---- Flat tops ----------------------------------------------------------- */

static E_INLINE e_fx r_mean_z(const r_pv *a, const r_pv *b, const r_pv *d)
{
    return (e_fx)(((int64_t)a->p.z + b->p.z + d->p.z) / 3);
}

/* Top of the run [a, b) of row gz (chunk origin gx0), with a vertex at every
 * bit of mask_n on its north edge and of mask_s on its south edge: a strip of
 * triangles between the two edges. Forced inline: it is the main loop of the
 * grid, and the compilers would otherwise keep it out of line. */
static E_INLINE void r_grid_top(e_render_frame *f, int gx0, int gz, int a, int b,
                                const e_cell *cell, uint32_t mask_n, uint32_t mask_s)
{
    r_pv pn[E_CHUNK_CELLS + 1], ps[E_CHUNK_CELLS + 1];   /* north, south edge */
    int xn[E_CHUNK_CELLS + 1], xs[E_CHUNK_CELLS + 1];    /* their cell offsets */
    int nn = 0, ns = 0, i, j;
    e_fx y = e_cell_top(cell);
    e_fx z0 = (e_fx)gz << E_CELL_SHIFT, z1 = z0 + E_CELL_SIZE;
    r_attr at;

    if (f->view.pos.y <= y) return; /* a top is only seen from above */
    if (!e_view_box_visible(&f->view, e_v3((e_fx)(gx0 + a) << E_CELL_SHIFT, y, z0),
                            e_v3((e_fx)(gx0 + b) << E_CELL_SHIFT, y, z1)))
        return;

    for (i = a; i <= b; i++) {
        e_fx x = (e_fx)(gx0 + i) << E_CELL_SHIFT;
        if ((mask_n >> i) & 1u) {
            xn[nn] = i;
            r_pv_world(f, &pn[nn++], x, y, z0);
        }
        if ((mask_s >> i) & 1u) {
            xs[ns] = i;
            r_pv_world(f, &ps[ns++], x, y, z1);
        }
    }

    at.cull = 0;
    i = 0;
    j = 0;
    while (i < nn - 1 || j < ns - 1) {
        r_pv *p0, *p1, *p2;
        /* Advance along the edge whose next vertex comes first. */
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
        r_floor_attr(f, &at, cell->ground, f->r->light_top, y, r_mean_z(p0, p1, p2));
        r_emit(f, p0, p1, p2, &at);
    }
}

/* ---- Vertical sides ------------------------------------------------------ */

/* A vertical quad from (xa, za) to (xb, zb), from height loa up to hia at the
 * first end and from lob up to hib at the second (lo <= hi at each end; one
 * end may be a single point), in the ground material of `hi_cell`, facing
 * `facing` (R_FACING_*). */
static void r_grid_side4(e_render_frame *f, e_fx xa, e_fx za, e_fx xb, e_fx zb, e_fx loa,
                         e_fx hia, e_fx lob, e_fx hib, const e_cell *hi_cell, int facing)
{
    const e_material *m = &f->data->materials[hi_cell->ground];
    r_pv p[4];
    r_attr at;
    e_vec3 bmin = e_v3(e_fxmin(xa, xb), e_fxmin(loa, lob), e_fxmin(za, zb));
    e_vec3 bmax = e_v3(e_fxmax(xa, xb), e_fxmax(hia, hib), e_fxmax(za, zb));
    e_fx zfog;

    if (!e_view_box_visible(&f->view, bmin, bmax)) return;
    /* Fog depth: the mean depth of the corners, but at least the smallest depth
     * any on-screen point of the quad can have: a long quad with corners
     * off-screen gets no less fog than its visible part, which reaches full fog
     * before the window edge. */
    zfog = e_render_min_depth(&f->view, bmin.x, bmax.x, bmin.z, bmax.z);
    r_pv_world(f, &p[0], xa, loa - E_RENDER_SKIRT, za);
    r_pv_world(f, &p[1], xb, lob - E_RENDER_SKIRT, zb);
    r_pv_world(f, &p[2], xb, hib, zb);
    r_pv_world(f, &p[3], xa, hia, za);
    at.kind = E_RENDER_FLAT;
    at.mat = hi_cell->ground;
    at.light = e_render_light_level(m, f->r->light_side[facing]);
    at.plane = E_RENDER_NO_PLANE;
    at.cull = 0;
    at.uv = NULL;
    /* One fog level for the quad (two would show its diagonal). */
    zfog = e_fxmax(zfog, (e_fx)(((int64_t)p[0].p.z + p[1].p.z + p[2].p.z + p[3].p.z) >> 2));
    at.fog = e_render_fog_level(f->r, m, zfog);
    r_emit(f, &p[0], &p[1], &p[2], &at);
    r_emit(f, &p[0], &p[2], &p[3], &at);
}

/* A vertical quad between heights lo and hi along the whole segment. */
static E_INLINE void r_grid_side(e_render_frame *f, e_fx xa, e_fx za, e_fx xb, e_fx zb,
                                 e_fx lo, e_fx hi, const e_cell *hi_cell, int facing)
{
    r_grid_side4(f, xa, za, xb, zb, lo, hi, lo, hi, hi_cell, facing);
}

/* ---- Sides next to sloped cells ------------------------------------------ */

/* The edges of a cell, and the corners at their two ends: north and south
 * from west to east, west and east from north to south. */
enum { R_EDGE_N = 0, R_EDGE_S = 1, R_EDGE_W = 2, R_EDGE_E = 3 };
static const uint8_t r_edge_corners[4][2] = {
    { E_SLOPE_NW, E_SLOPE_NE }, { E_SLOPE_SW, E_SLOPE_SE },
    { E_SLOPE_NW, E_SLOPE_SW }, { E_SLOPE_NE, E_SLOPE_SE },
};

/* Heights of the ends of edge `edge` (R_EDGE_*) of cell (gx, gz). */
static void r_edge_heights(const e_world *w, const e_cell *cell, int gx, int gz, int edge,
                           e_fx *h0, e_fx *h1)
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
 * looks to the minus side. along_x: the edge runs along X (a north or south
 * side), else along Z. */
static void r_slope_part(e_render_frame *f, e_fx x0, e_fx z0, e_fx x1, e_fx z1, e_fx lo0,
                         e_fx hi0, e_fx lo1, e_fx hi1, const e_cell *hc, int plus, int along_x)
{
    const e_vec3 *cam = &f->view.pos;
    if (hc->flags & E_CELL_NO_FLOOR) return;
    if (along_x) {
        if (plus ? cam->z >= z0 : cam->z <= z0) return;
        r_grid_side4(f, x0, z0, x1, z1, lo0, hi0, lo1, hi1, hc,
                     plus ? R_FACING_NEG_Z : R_FACING_POS_Z);
    } else {
        if (plus ? cam->x >= x0 : cam->x <= x0) return;
        r_grid_side4(f, x0, z0, x1, z1, lo0, hi0, lo1, hi1, hc,
                     plus ? R_FACING_NEG_X : R_FACING_POS_X);
    }
}

/* The side on the edge from (x0, z0) to (x1, z1) between cell ca (minus side,
 * edge heights a0, a1) and cell cb (plus side, b0, b1), when either is sloped:
 * the higher cell's material, two parts with a triangle each when the edges
 * cross. */
static void r_grid_side_slope(e_render_frame *f, e_fx x0, e_fx z0, e_fx x1, e_fx z1, e_fx a0,
                              e_fx a1, e_fx b0, e_fx b1, const e_cell *ca, const e_cell *cb,
                              int along_x)
{
    e_fx d0 = a0 - b0, d1 = a1 - b1;
    if (d0 >= 0 && d1 >= 0) {
        if (d0 != 0 || d1 != 0) r_slope_part(f, x0, z0, x1, z1, b0, a0, b1, a1, ca, 0, along_x);
    } else if (d0 <= 0 && d1 <= 0) {
        r_slope_part(f, x0, z0, x1, z1, a0, b0, a1, b1, cb, 1, along_x);
    } else {
        /* The edges cross at t = d0 / (d0 - d1), where both are at hm. */
        int64_t den = (int64_t)d0 - d1;
        e_fx xm = x0 + (e_fx)(((int64_t)(x1 - x0) * d0) / den);
        e_fx zm = z0 + (e_fx)(((int64_t)(z1 - z0) * d0) / den);
        e_fx hm = a0 + (e_fx)(((int64_t)(a1 - a0) * d0) / den);
        if (d0 > 0) {
            r_slope_part(f, x0, z0, xm, zm, b0, a0, hm, hm, ca, 0, along_x);
            r_slope_part(f, xm, zm, x1, z1, hm, hm, a1, b1, cb, 1, along_x);
        } else {
            r_slope_part(f, x0, z0, xm, zm, a0, b0, hm, hm, cb, 1, along_x);
            r_slope_part(f, xm, zm, x1, z1, hm, hm, b1, a1, ca, 0, along_x);
        }
    }
}

/* The top of sloped cell (gx, gz): its two triangles, textured like the flat
 * tops (one repeat per cell, laid in world X/Z) with perspective-correct
 * textured triangles, each with its own light and fog level. */
static void r_grid_slope(e_render_frame *f, int gx, int gz, const e_cell *cell)
{
    const e_slope *s = e_world_slope_at(f->w, gx, gz);
    const e_material *m = &f->data->materials[cell->ground];
    e_fx x0 = (e_fx)gx << E_CELL_SHIFT, z0 = (e_fx)gz << E_CELL_SHIFT;
    e_fx lo = (e_fx)s->h[0], hi = lo;
    r_pv p[4];
    e_uv uv[2][3];
    r_attr at;
    int k, tex = m->texture != E_NO_TEXTURE;
    int16_t span = 0;   /* one texture repeat, in e_uv units */

    for (k = 1; k < 4; k++) {
        lo = e_fxmin(lo, (e_fx)s->h[k]);
        hi = e_fxmax(hi, (e_fx)s->h[k]);
    }
    if (!e_view_box_visible(&f->view, e_v3(x0, lo * E_HEIGHT_STEP, z0),
                            e_v3(x0 + E_CELL_SIZE, hi * E_HEIGHT_STEP, z0 + E_CELL_SIZE)))
        return;
    r_pv_world(f, &p[E_SLOPE_NW], x0, (e_fx)s->h[E_SLOPE_NW] * E_HEIGHT_STEP, z0);
    r_pv_world(f, &p[E_SLOPE_NE], x0 + E_CELL_SIZE, (e_fx)s->h[E_SLOPE_NE] * E_HEIGHT_STEP, z0);
    r_pv_world(f, &p[E_SLOPE_SW], x0, (e_fx)s->h[E_SLOPE_SW] * E_HEIGHT_STEP, z0 + E_CELL_SIZE);
    r_pv_world(f, &p[E_SLOPE_SE], x0 + E_CELL_SIZE, (e_fx)s->h[E_SLOPE_SE] * E_HEIGHT_STEP,
               z0 + E_CELL_SIZE);
    if (tex) span = (int16_t)(1 << (f->data->textures[m->texture].log2w + E_UV_SHIFT));
    /* Counter-clockwise from above: NW, SE, NE and NW, SW, SE. */
    uv[0][0].u = 0;    uv[0][0].v = 0;
    uv[0][1].u = span; uv[0][1].v = span;
    uv[0][2].u = span; uv[0][2].v = 0;
    uv[1][0].u = 0;    uv[1][0].v = 0;
    uv[1][1].u = 0;    uv[1][1].v = span;
    uv[1][2].u = span; uv[1][2].v = span;
    at.mat = cell->ground;
    at.plane = E_RENDER_NO_PLANE;
    at.cull = 1;
    at.kind = tex ? E_RENDER_TEX : E_RENDER_FLAT;
    for (k = 0; k < 2; k++) {
        r_pv *a = &p[E_SLOPE_NW];
        r_pv *b = k == 0 ? &p[E_SLOPE_SE] : &p[E_SLOPE_SW];
        r_pv *d = k == 0 ? &p[E_SLOPE_NE] : &p[E_SLOPE_SE];
        at.light = e_render_light_level(m, s->light[k]);
        at.fog = e_render_fog_level(f->r, m, r_mean_z(a, b, d));
        at.uv = tex ? uv[k] : NULL;
        r_emit(f, a, b, d, &at);
    }
}

/* ---- A chunk, row by row ------------------------------------------------- */

/* The tops of row gz: one polygon per run, one pair of triangles per sloped
 * cell. rowp and rown are the rows to its north and south, mp, mc and mn the
 * run boundaries of the three. */
static void r_grid_row_tops(e_render_frame *f, int gx0, int gz, const e_cell *rowp,
                            const e_cell *row, const e_cell *rown, uint32_t mp, uint32_t mc,
                            uint32_t mn)
{
    /* An edge above a north or south side also gets the vertices where that
     * side is split (R_SIDE_SPLIT), so that the side's top edge meets it
     * without a T-junction. */
    uint32_t hn = r_higher(row, rowp) & R_SIDE_SPLIT;
    uint32_t hs = r_higher(row, rown) & R_SIDE_SPLIT;
    int a, b;

    for (a = 0; a < E_CHUNK_CELLS; a = b) {
        for (b = a + 1; !((mc >> b) & 1u); b++) {
        }
        if (row[a].flags & E_CELL_NO_FLOOR) continue;
        if (row[a].flags & E_CELL_SLOPED)
            r_grid_slope(f, gx0 + a, gz, &row[a]);
        else
            r_grid_top(f, gx0, gz, a, b, &row[a], mp | mc | hn, mn | mc | hs);
    }
}

/* The sides facing north or south, on the line between rows gz - 1 (rowp) and
 * gz (row): one quad per piece of at most R_SIDE_PIECE cells, so that each
 * piece gets its own fog level (a long kerb would otherwise be fogged as a
 * whole). */
static void r_grid_row_sides_ns(e_render_frame *f, int gx0, int gz, const e_cell *rowp,
                                const e_cell *row, uint32_t mp, uint32_t mc)
{
    const e_view *v = &f->view;
    e_fx zl = (e_fx)gz << E_CELL_SHIFT;
    uint32_t mu = mp | mc | R_SIDE_SPLIT;
    int a, b;

    for (a = 0; a < E_CHUNK_CELLS; a = b) {
        const e_cell *ca = &rowp[a], *cb = &row[a];
        for (b = a + 1; !((mu >> b) & 1u); b++) {
        }
        if ((ca->flags | cb->flags) & E_CELL_SLOPED) {
            /* A piece next to a sloped cell is a single cell. */
            e_fx a0, a1, b0, b1;
            r_edge_heights(f->w, ca, gx0 + a, gz - 1, R_EDGE_S, &a0, &a1);
            r_edge_heights(f->w, cb, gx0 + a, gz, R_EDGE_N, &b0, &b1);
            r_grid_side_slope(f, (e_fx)(gx0 + a) << E_CELL_SHIFT, zl,
                              (e_fx)(gx0 + a + 1) << E_CELL_SHIFT, zl, a0, a1, b0, b1, ca, cb,
                              1);
            continue;
        }
        if (ca->height == cb->height) continue;
        if (ca->height > cb->height) {
            /* North cell higher: the face looks south (+Z). */
            if ((ca->flags & E_CELL_NO_FLOOR) || v->pos.z <= zl) continue;
            r_grid_side(f, (e_fx)(gx0 + a) << E_CELL_SHIFT, zl,
                        (e_fx)(gx0 + b) << E_CELL_SHIFT, zl, e_cell_top(cb), e_cell_top(ca), ca,
                        R_FACING_POS_Z);
        } else {
            if ((cb->flags & E_CELL_NO_FLOOR) || v->pos.z >= zl) continue;
            r_grid_side(f, (e_fx)(gx0 + b) << E_CELL_SHIFT, zl,
                        (e_fx)(gx0 + a) << E_CELL_SHIFT, zl, e_cell_top(ca), e_cell_top(cb), cb,
                        R_FACING_NEG_Z);
        }
    }
}

/* The sides facing west or east of row gz, at its run boundaries mc; roww is
 * the row's part in the chunk to the west (NULL on the map edge). */
static void r_grid_row_sides_we(e_render_frame *f, int gx0, int gz, const e_cell *row,
                                const e_cell *roww, uint32_t mc)
{
    const e_view *v = &f->view;
    e_fx zl = (e_fx)gz << E_CELL_SHIFT;
    int a;

    for (a = 0; a < E_CHUNK_CELLS; a++) {
        const e_cell *ca, *cb;
        e_fx xl;
        if (!((mc >> a) & 1u)) continue;
        if (a == 0) {
            if (roww == NULL) continue; /* map edge */
            ca = &roww[E_CHUNK_CELLS - 1];
        } else {
            ca = &row[a - 1];
        }
        cb = &row[a];
        xl = (e_fx)(gx0 + a) << E_CELL_SHIFT;
        if ((ca->flags | cb->flags) & E_CELL_SLOPED) {
            e_fx a0, a1, b0, b1;
            r_edge_heights(f->w, ca, gx0 + a - 1, gz, R_EDGE_E, &a0, &a1);
            r_edge_heights(f->w, cb, gx0 + a, gz, R_EDGE_W, &b0, &b1);
            r_grid_side_slope(f, xl, zl, xl, zl + E_CELL_SIZE, a0, a1, b0, b1, ca, cb, 0);
            continue;
        }
        if (ca->height == cb->height) continue;
        if (ca->height > cb->height) {
            /* West cell higher: the face looks east (+X). */
            if ((ca->flags & E_CELL_NO_FLOOR) || v->pos.x <= xl) continue;
            r_grid_side(f, xl, zl + E_CELL_SIZE, xl, zl, e_cell_top(cb), e_cell_top(ca), ca,
                        R_FACING_POS_X);
        } else {
            if ((cb->flags & E_CELL_NO_FLOOR) || v->pos.x >= xl) continue;
            r_grid_side(f, xl, zl, xl, zl + E_CELL_SIZE, e_cell_top(ca), e_cell_top(cb), cb,
                        R_FACING_NEG_X);
        }
    }
}

/* All the grid surfaces of chunk (ccx, ccz): row by row, north to south, the
 * tops, the sides on the row's north line and the sides between its cells. */
static void r_grid_chunk(e_render_frame *f, int ccx, int ccz)
{
    const e_world *w = f->w;
    int gx0 = ccx * E_CHUNK_CELLS, gz0 = ccz * E_CHUNK_CELLS;
    const e_cell *rowp = r_row(w, ccx, gz0 - 1);
    const e_cell *row = r_row(w, ccx, gz0);
    uint32_t mp = r_row_breaks(rowp), mc = r_row_breaks(row), mn;
    int z;

    for (z = 0; z < E_CHUNK_CELLS; z++) {
        int gz = gz0 + z;
        const e_cell *rown = r_row(w, ccx, gz + 1);
        const e_cell *roww = r_row(w, ccx - 1, gz);
        mn = r_row_breaks(rown);
        if (row == NULL) break;

        r_grid_row_tops(f, gx0, gz, rowp, row, rown, mp, mc, mn);
        if (rowp != NULL) r_grid_row_sides_ns(f, gx0, gz, rowp, row, mp, mc);
        r_grid_row_sides_we(f, gx0, gz, row, roww, mc);

        rowp = row;
        row = rown;
        mp = mc;
        mc = mn;
    }
}

#endif /* E_RENDER_GRID_H */
