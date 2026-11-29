/*
 * e_world_internal.h - what the world's modules share: cell lookup and the
 * volumes. Included by e_world*.c only; the public interface and the rules
 * are in e_world.h.
 *
 *   e_world.c          the map: init, cells, sloped cells, instances and
 *                      props, the active chunks
 *   e_world_volume.c   the volumes of the placed objects: iteration, geometry,
 *                      zones
 *   e_world_move.c     heights, floors and box movement
 *   e_world_raycast.c  a segment against the cells and the volumes
 */
#ifndef E_WORLD_INTERNAL_H
#define E_WORLD_INTERNAL_H

#include "e_world.h"

/* ---- Cells --------------------------------------------------------------- */

/* The cell returned outside the map (e_world.c). */
extern const e_cell e_world_border_cell;

/* The cell coordinate of a world coordinate along X or Z. */
static E_INLINE int e_world_cell_coord(e_fx x)
{
    return (int)(x >> E_CELL_SHIFT);
}

/* e_world_cell_at, inline for the loops over cells. */
static E_INLINE const e_cell *e_world_cell(const e_world *w, int cx, int cz)
{
    const e_chunk *ch;
    if ((uint32_t)cx >= (uint32_t)w->cells_w || (uint32_t)cz >= (uint32_t)w->cells_h) {
        return &e_world_border_cell;
    }
    ch = e_world_chunk_of_cell(w, cx, cz);
    if (E_UNLIKELY(ch->cells == NULL)) {
        E_FAIL("e_world_cell_at: compressed chunks are not supported");
        return &e_world_border_cell;
    }
    return &ch->cells[((cz & (E_CHUNK_CELLS - 1)) << E_CHUNK_CELLS_SHIFT) |
                      (cx & (E_CHUNK_CELLS - 1))];
}

/* ---- Volumes (e_world_volume.c) ------------------------------------------ */

/* e_vplane_eval, inline for the loops over a base's points. */
static E_INLINE e_fx e_world_vplane(const e_volume *v, const e_vplane *p, e_fx x, e_fx z)
{
    if (p->gx == 0 && p->gz == 0) return p->h0;
    return p->h0 + e_fxmul(p->gx, x - v->pts[0].x) + e_fxmul(p->gz, z - v->pts[0].z);
}

/* Iterates the volumes listed by the chunks over the cells [cx0, cx1] x
 * [cz0, cz1] whose cell rectangle overlaps them. A volume over two chunks is
 * returned twice: every use gives the same result for a repeat. */
typedef struct e_vol_iter {
    const e_world *w;
    int cx0, cx1, cz0, cz1;     /* cells, clipped to the map */
    int kx0, kx1, kz1, kx, kz;  /* chunks: the range, and the current one */
    uint32_t i;                 /* next volume reference of the current chunk */
} e_vol_iter;

void e_world_vol_begin(e_vol_iter *it, const e_world *w, int cx0, int cx1, int cz0, int cz1);

/* The next volume, or NULL at the end. */
const e_volume *e_world_vol_next(e_vol_iter *it);

/* Iterates the volumes over the footprint [x0, x1) x [z0, z1). */
static E_INLINE void e_world_vol_begin_rect(e_vol_iter *it, const e_world *w, e_fx x0, e_fx x1,
                                            e_fx z0, e_fx z1)
{
    e_world_vol_begin(it, w, e_world_cell_coord(x0), e_world_cell_coord(x1 - 1),
                      e_world_cell_coord(z0), e_world_cell_coord(z1 - 1));
}

/* Lowest bottom and highest top of v over its overlap with the footprint
 * [x0, x1] x [z0, z1]; 0 when they do not overlap. */
int e_world_vol_span(const e_volume *v, e_fx x0, e_fx x1, e_fx z0, e_fx z1, e_fx *bot,
                     e_fx *top);

/* Extent of v along X (axis_z == 0) or Z inside the band [lo, hi] of the other
 * axis: *mn and *mx; 0 when it has no area there. */
int e_world_vol_extent(const e_volume *v, int axis_z, e_fx lo, e_fx hi, e_fx *mn, e_fx *mx);

/* Is (x, z) inside the base of v? Like a cell, the base holds its west and
 * north edges, not its east and south ones (outward normal towards -X, or
 * -Z along X), so that two volumes or a volume and a cell sharing an edge
 * never both hold a point. */
int e_world_vol_contains(const e_volume *v, e_fx x, e_fx z);

#endif /* E_WORLD_INTERNAL_H */
