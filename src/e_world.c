/*
 * e_world.c - cell grid, active chunks, box movement and raycast (task T6).
 * The rules are documented in e_world.h.
 */
#include "e_world.h"

#include <string.h>

E_STATIC_ASSERT(E_CELL_SIZE == ((e_fx)1 << E_CELL_SHIFT), cell_shift_matches_cell_size);
E_STATIC_ASSERT(E_CHUNK_CELLS == 16, chunk_is_16_cells_wide);
E_STATIC_ASSERT(E_CHUNK_SIZE == ((e_fx)1 << E_CHUNK_SHIFT), chunk_shift_matches_chunk_size);
E_STATIC_ASSERT(E_ACTIVE_CHUNKS_SIDE >= 1, active_set_is_not_empty);

/* Largest map side in chunks, so that every coordinate fits in e_fx. */
#define E_WORLD_MAX_CHUNKS_SIDE 1023

/* Largest sub-step of e_world_move_box on each axis: half a cell. */
#define E_MOVE_SUBSTEP_SHIFT (E_CELL_SHIFT - 1)

/* Returned outside the map. */
static const e_cell e_world_border = { E_WORLD_BORDER_HEIGHT, 0, E_CELL_SOLID, 0 };

/* ------------------------------------------------------------------------- */
/* Init and cells                                                            */
/* ------------------------------------------------------------------------- */

void e_world_init(e_world *w, const e_game_data *data)
{
    E_ASSERT(w != NULL && data != NULL);
    E_ASSERT(data->version == E_ASSETS_VERSION);
    E_ASSERT(data->chunks != NULL);
    E_ASSERT(data->chunks_w >= 1 && data->chunks_w <= E_WORLD_MAX_CHUNKS_SIDE);
    E_ASSERT(data->chunks_h >= 1 && data->chunks_h <= E_WORLD_MAX_CHUNKS_SIDE);

    memset(w, 0, sizeof *w);
    w->data = data;
    w->chunks_w = (int32_t)data->chunks_w;
    w->chunks_h = (int32_t)data->chunks_h;
    w->cells_w = w->chunks_w * E_CHUNK_CELLS;
    w->cells_h = w->chunks_h * E_CHUNK_CELLS;
    w->size_x = w->chunks_w * E_CHUNK_SIZE;
    w->size_z = w->chunks_h * E_CHUNK_SIZE;
    w->active_count = 0;
}

const e_cell *e_world_cell_at(const e_world *w, int cx, int cz)
{
    const e_chunk *ch;
    if ((uint32_t)cx >= (uint32_t)w->cells_w || (uint32_t)cz >= (uint32_t)w->cells_h) {
        return &e_world_border;
    }
    ch = &w->data->chunks[(cz >> 4) * w->chunks_w + (cx >> 4)];
    if (E_UNLIKELY(ch->cells == NULL)) {
        E_FAIL("e_world_cell_at: compressed chunks are not supported");
        return &e_world_border;
    }
    return &ch->cells[((cz & 15) << 4) | (cx & 15)];
}

const e_cell *e_world_cell_at_pos(const e_world *w, e_fx x, e_fx z)
{
    return e_world_cell_at(w, (int)(x >> E_CELL_SHIFT), (int)(z >> E_CELL_SHIFT));
}

/* ------------------------------------------------------------------------- */
/* Sloped cells                                                              */
/* ------------------------------------------------------------------------- */

const e_slope *e_world_slope_at(const e_world *w, int cx, int cz)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    const e_chunk *ch;
    if (!(c->flags & E_CELL_SLOPED)) return NULL;
    ch = &w->data->chunks[(cz >> 4) * w->chunks_w + (cx >> 4)];
    E_ASSERT(ch->slopes != NULL && c->slope < ch->nslopes);
    return &ch->slopes[c->slope];
}

/* Corner k of a slope, in metres. */
static E_INLINE e_fx slope_h(const e_slope *s, int k)
{
    return (e_fx)s->h[k] * E_HEIGHT_STEP;
}

/* (a * t) / E_CELL_SIZE for a height difference a and an offset t in a cell. */
static E_INLINE e_fx slope_scale(e_fx a, e_fx t)
{
    return (e_fx)(((int64_t)a * t) >> E_CELL_SHIFT);
}

e_fx e_slope_eval(const e_slope *s, e_fx u, e_fx v)
{
    e_fx nw = slope_h(s, E_SLOPE_NW);
    if (u >= v)
        return nw + slope_scale(slope_h(s, E_SLOPE_NE) - nw, u) +
               slope_scale(slope_h(s, E_SLOPE_SE) - slope_h(s, E_SLOPE_NE), v);
    return nw + slope_scale(slope_h(s, E_SLOPE_SE) - slope_h(s, E_SLOPE_SW), u) +
           slope_scale(slope_h(s, E_SLOPE_SW) - nw, v);
}

e_fx e_world_height_at(const e_world *w, e_fx x, e_fx z)
{
    int cx = (int)(x >> E_CELL_SHIFT), cz = (int)(z >> E_CELL_SHIFT);
    const e_cell *c = e_world_cell_at(w, cx, cz);
    if (!(c->flags & E_CELL_SLOPED)) return e_cell_top(c);
    return e_slope_eval(e_world_slope_at(w, cx, cz), x & (E_CELL_SIZE - 1),
                        z & (E_CELL_SIZE - 1));
}

/* Highest point of cell (cx, cz) inside the footprint [x0, x1) x [z0, z1). */
static e_fx cell_top_over(const e_world *w, int cx, int cz, const e_cell *c, e_fx x0,
                          e_fx x1, e_fx z0, e_fx z1)
{
    const e_slope *s;
    e_fx bx, bz, u0, u1, v0, v1, top, t0, t1;
    if (!(c->flags & E_CELL_SLOPED)) return e_cell_top(c);
    s = e_world_slope_at(w, cx, cz);
    bx = (e_fx)cx * E_CELL_SIZE;
    bz = (e_fx)cz * E_CELL_SIZE;
    u0 = e_fxmax(x0 - bx, 0);
    u1 = e_fxmin(x1 - bx, E_CELL_SIZE);
    v0 = e_fxmax(z0 - bz, 0);
    v1 = e_fxmin(z1 - bz, E_CELL_SIZE);
    /* Each triangle is a plane, so the highest point of the covered rectangle
     * is one of its corners or a point where the diagonal u == v crosses it. */
    top = e_fxmax(e_fxmax(e_slope_eval(s, u0, v0), e_slope_eval(s, u1, v0)),
                  e_fxmax(e_slope_eval(s, u0, v1), e_slope_eval(s, u1, v1)));
    t0 = e_fxmax(u0, v0);
    t1 = e_fxmin(u1, v1);
    if (t0 <= t1) {
        top = e_fxmax(top, e_fxmax(e_slope_eval(s, t0, t0), e_slope_eval(s, t1, t1)));
    }
    return top;
}

/* ------------------------------------------------------------------------- */
/* Movement                                                                  */
/* ------------------------------------------------------------------------- */

/* Result of scanning the cells of a footprint. */
typedef struct {
    e_fx floor;           /* highest top among the non-blocking cells */
    int blocked;          /* some cell blocks */
    int bmin, bmax;       /* range of blocking cell indices along the axis */
} e_scan;

/* Scans the footprint [x0, x1) x [z0, z1). A cell blocks when it is the border
 * or its top within the footprint is above `limit`, or above
 * `limit - E_STEP_MAX` (the feet) for a steep cell. bmin / bmax are cell
 * indices along X (axis_z == 0) or Z (axis_z == 1). */
static e_scan scan_footprint(const e_world *w, e_fx x0, e_fx x1, e_fx z0, e_fx z1,
                             e_fx limit, int axis_z)
{
    int cx0 = (int)(x0 >> E_CELL_SHIFT), cx1 = (int)((x1 - 1) >> E_CELL_SHIFT);
    int cz0 = (int)(z0 >> E_CELL_SHIFT), cz1 = (int)((z1 - 1) >> E_CELL_SHIFT);
    int cx, cz;
    e_scan r;
    r.floor = E_FX_MIN;
    r.blocked = 0;
    r.bmin = INT32_MAX;
    r.bmax = INT32_MIN;
    for (cz = cz0; cz <= cz1; ++cz) {
        for (cx = cx0; cx <= cx1; ++cx) {
            const e_cell *c = e_world_cell_at(w, cx, cz);
            e_fx top = cell_top_over(w, cx, cz, c, x0, x1, z0, z1);
            if (c == &e_world_border || top > limit ||
                ((c->flags & E_CELL_STEEP) && top > limit - E_STEP_MAX)) {
                int k = axis_z ? cz : cx;
                r.blocked = 1;
                if (k < r.bmin) r.bmin = k;
                if (k > r.bmax) r.bmax = k;
            } else if (top > r.floor) {
                r.floor = top;
            }
        }
    }
    return r;
}

e_fx e_world_floor_under(const e_world *w, e_fx x, e_fx z, e_fx half_w)
{
    int cx0 = (int)((x - half_w) >> E_CELL_SHIFT), cx1 = (int)((x + half_w - 1) >> E_CELL_SHIFT);
    int cz0 = (int)((z - half_w) >> E_CELL_SHIFT), cz1 = (int)((z + half_w - 1) >> E_CELL_SHIFT);
    int cx, cz;
    e_fx floor = E_FX_MIN;
    E_ASSERT(half_w > 0);
    for (cz = cz0; cz <= cz1; ++cz) {
        for (cx = cx0; cx <= cx1; ++cx) {
            const e_cell *c = e_world_cell_at(w, cx, cz);
            e_fx top = cell_top_over(w, cx, cz, c, x - half_w, x + half_w, z - half_w,
                                     z + half_w);
            if (top > floor) floor = top;
        }
    }
    return floor;
}

/* Moves the body by d along one axis (0 = X, 1 = Z), stopping flush against
 * blocking cells, then steps up onto the floor it now covers. */
static void move_axis(const e_world *w, e_body *b, e_fx d, int axis_z)
{
    e_fx hw = b->half_w;
    e_fx *p = axis_z ? &b->z : &b->x;
    e_fx q = axis_z ? b->x : b->z;
    e_fx np = *p + d;
    e_fx limit = b->y + E_STEP_MAX;
    e_scan s;

    if (d == 0) return;
    s = axis_z ? scan_footprint(w, q - hw, q + hw, np - hw, np + hw, limit, 1)
               : scan_footprint(w, np - hw, np + hw, q - hw, q + hw, limit, 0);
    if (s.blocked) {
        /* Flush against the first blocking cell, never backwards. */
        if (d > 0) {
            np = e_fxmax(*p, e_fxmin(np, (e_fx)s.bmin * E_CELL_SIZE - hw));
        } else {
            np = e_fxmin(*p, e_fxmax(np, (e_fx)(s.bmax + 1) * E_CELL_SIZE + hw));
        }
        s = axis_z ? scan_footprint(w, q - hw, q + hw, np - hw, np + hw, limit, 1)
                   : scan_footprint(w, np - hw, np + hw, q - hw, q + hw, limit, 0);
    }
    *p = np;
    if (s.floor > b->y) {
        b->y = s.floor;
        if (b->vy < 0) b->vy = 0;
        b->on_ground = 1;
    }
}

void e_world_move_box(const e_world *w, e_body *b, e_fx dx, e_fx dz, e_fx dt)
{
    e_fx m = e_fxmax(e_fxabs(dx), e_fxabs(dz));
    int32_t n = (int32_t)((m + ((e_fx)1 << E_MOVE_SUBSTEP_SHIFT) - 1) >> E_MOVE_SUBSTEP_SHIFT);
    int was_ground = b->on_ground;
    e_fx vy0, floor, ny;
    int32_t i;

    E_ASSERT(b->half_w > 0);
    if (n > 0) {
        /* n sub-steps of at most half a cell; the last one takes the rest. */
        e_fx sx = dx / n, sz = dz / n;
        for (i = 0; i < n; ++i) {
            e_fx ex = i == n - 1 ? dx - sx * (n - 1) : sx;
            e_fx ez = i == n - 1 ? dz - sz * (n - 1) : sz;
            move_axis(w, b, ex, 0);
            move_axis(w, b, ez, 1);
        }
    }

    /* Gravity, then landing or sticking to the floor. */
    was_ground |= b->on_ground;
    vy0 = b->vy;
    b->vy -= e_fxmul(E_GRAVITY, dt);
    ny = b->y + e_fxmul(b->vy, dt);
    floor = e_world_floor_under(w, b->x, b->z, b->half_w);
    if (ny <= floor || (was_ground && vy0 <= 0 && b->y - floor <= E_STEP_MAX)) {
        b->y = floor;
        b->vy = 0;
        b->on_ground = 1;
    } else {
        b->y = ny;
        b->on_ground = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Active chunks                                                             */
/* ------------------------------------------------------------------------- */

void e_world_update_active(e_world *w, e_fx x, e_fx z)
{
    int32_t ccx = (int32_t)(x >> E_CHUNK_SHIFT), ccz = (int32_t)(z >> E_CHUNK_SHIFT);
    int32_t x0, z0, x1, z1, cx, cz;
    uint32_t n = 0;

    if (ccx < 0) ccx = 0;
    if (ccx > w->chunks_w - 1) ccx = w->chunks_w - 1;
    if (ccz < 0) ccz = 0;
    if (ccz > w->chunks_h - 1) ccz = w->chunks_h - 1;
    x0 = ccx - E_ACTIVE_CHUNKS_SIDE / 2;
    z0 = ccz - E_ACTIVE_CHUNKS_SIDE / 2;
    x1 = x0 + E_ACTIVE_CHUNKS_SIDE;
    z1 = z0 + E_ACTIVE_CHUNKS_SIDE;
    if (x0 < 0) x0 = 0;
    if (z0 < 0) z0 = 0;
    if (x1 > w->chunks_w) x1 = w->chunks_w;
    if (z1 > w->chunks_h) z1 = w->chunks_h;

    if (w->active_count != 0 && x0 == w->active_x0 && z0 == w->active_z0 &&
        x1 == w->active_x1 && z1 == w->active_z1) {
        return;
    }
    for (cz = z0; cz < z1; ++cz) {
        for (cx = x0; cx < x1; ++cx) {
            const e_chunk *ch = &w->data->chunks[cz * w->chunks_w + cx];
            e_world_active *a = &w->active[n++];
            E_ASSERT(ch->cells != NULL); /* version 1: uncompressed only */
            a->chunk = ch;
            a->cells = ch->cells;
            a->cx = (int16_t)cx;
            a->cz = (int16_t)cz;
        }
    }
    w->active_x0 = x0;
    w->active_z0 = z0;
    w->active_x1 = x1;
    w->active_z1 = z1;
    w->active_count = n;
}

const e_chunk *e_world_active_chunk(const e_world *w, uint32_t i, int *cx, int *cz)
{
    const e_world_active *a;
    if (i >= w->active_count) {
        E_FAIL("e_world_active_chunk: index out of range");
        return NULL;
    }
    a = &w->active[i];
    if (cx != NULL) *cx = a->cx;
    if (cz != NULL) *cz = a->cz;
    return a->chunk;
}

/* ------------------------------------------------------------------------- */
/* Raycast                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * Points of the segment are t = num / den with den > 0: t = 0 is 0 / 1, t = 1 is
 * 1 / 1, and the crossing of a boundary at distance d along X is d / |dx|.
 * y(t) < top  <=>  dy * num < (top - y0) * den, with no division.
 */
int e_world_raycast(const e_world *w, e_vec3 from, e_vec3 to, e_fx *hit_t)
{
    e_fx dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    int cx = (int)(from.x >> E_CELL_SHIFT), cz = (int)(from.z >> E_CELL_SHIFT);
    int ex = (int)(to.x >> E_CELL_SHIFT), ez = (int)(to.z >> E_CELL_SHIFT);
    int sx = dx > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
    int64_t ax = dx >= 0 ? (int64_t)dx : -(int64_t)dx;
    int64_t az = dz >= 0 ? (int64_t)dz : -(int64_t)dz;
    /* Distance along each axis from `from` to the next boundary crossed. */
    int64_t distx = dx > 0 ? ((int64_t)(cx + 1) << E_CELL_SHIFT) - from.x
                           : (int64_t)from.x - ((int64_t)cx << E_CELL_SHIFT);
    int64_t distz = dz > 0 ? ((int64_t)(cz + 1) << E_CELL_SHIFT) - from.z
                           : (int64_t)from.z - ((int64_t)cz << E_CELL_SHIFT);
    int64_t in_n = 0, in_d = 1, out_n, out_d;
    int32_t steps = (int32_t)((ex > cx ? ex - cx : cx - ex) + (ez > cz ? ez - cz : cz - ez));

    for (;;) {
        int last = steps == 0;
        int step_x = 0;
        int64_t rel = (int64_t)e_cell_top(e_world_cell_at(w, cx, cz)) - from.y;

        if (last) {
            out_n = 1;
            out_d = 1;
        } else {
            step_x = cx != ex && (cz == ez || distx * az <= distz * ax);
            out_n = step_x ? distx : distz;
            out_d = step_x ? ax : az;
        }

        /* The lowest point of the segment in this cell is at its entry when
         * rising (or level), at its exit when falling. */
        if (dy >= 0 ? (int64_t)dy * in_n < rel * in_d : (int64_t)dy * out_n < rel * out_d) {
            e_fx t;
            if ((int64_t)dy * in_n < rel * in_d) {
                t = (e_fx)((in_n << E_FX_SHIFT) / in_d);
            } else {
                /* Falling through the top inside the cell: y(t) == top. */
                t = (e_fx)((-rel << E_FX_SHIFT) / -(int64_t)dy);
            }
            if (hit_t != NULL) *hit_t = e_fxclamp(t, 0, E_FX_ONE);
            return 1;
        }
        if (last) break;

        in_n = out_n;
        in_d = out_d;
        if (step_x) {
            cx += sx;
            distx += E_CELL_SIZE;
        } else {
            cz += sz;
            distz += E_CELL_SIZE;
        }
        --steps;
    }
    if (hit_t != NULL) *hit_t = E_FX_ONE;
    return 0;
}
