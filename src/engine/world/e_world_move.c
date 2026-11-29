/*
 * e_world_move.c - heights, floors and box movement over the cells (sloped
 * ones included) and the blocking volumes. The rules are documented in
 * e_world.h.
 */
#include "e_world_internal.h"

/* Largest sub-step of e_world_move_box on each axis: half a cell. */
#define E_MOVE_SUBSTEP_SHIFT (E_CELL_SHIFT - 1)

/* ------------------------------------------------------------------------- */
/* Heights                                                                   */
/* ------------------------------------------------------------------------- */

/* Height of the terrain at (x, z). */
static e_fx terrain_at(const e_world *w, e_fx x, e_fx z)
{
    int cx = e_world_cell_coord(x), cz = e_world_cell_coord(z);
    const e_cell *c = e_world_cell(w, cx, cz);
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

e_fx e_world_height_at(const e_world *w, e_fx x, e_fx z)
{
    e_fx h = terrain_at(w, x, z);
    int cx = e_world_cell_coord(x), cz = e_world_cell_coord(z);
    e_vol_iter it;
    const e_volume *v;
    e_world_vol_begin(&it, w, cx, cx, cz, cz);
    while ((v = e_world_vol_next(&it)) != NULL) {
        if ((v->flags & E_VOL_BLOCKS) && e_world_vol_contains(v, x, z))
            h = e_fxmax(h, e_world_vplane(v, &v->top, x, z));
    }
    return h;
}

/* ------------------------------------------------------------------------- */
/* Floors and ceilings under a footprint                                     */
/* ------------------------------------------------------------------------- */

/* Highest floor under the footprint: the cell tops, and the tops of the
 * blocking volumes up to `limit`. */
static e_fx floor_below(const e_world *w, e_fx x, e_fx z, e_fx half_w, e_fx limit)
{
    int cx0 = e_world_cell_coord(x - half_w), cx1 = e_world_cell_coord(x + half_w - 1);
    int cz0 = e_world_cell_coord(z - half_w), cz1 = e_world_cell_coord(z + half_w - 1);
    int cx, cz;
    e_fx floor = E_FX_MIN;
    e_vol_iter it;
    const e_volume *v;
    E_ASSERT(half_w > 0);
    for (cz = cz0; cz <= cz1; ++cz) {
        for (cx = cx0; cx <= cx1; ++cx) {
            const e_cell *c = e_world_cell(w, cx, cz);
            e_fx top = cell_top_over(w, cx, cz, c, x - half_w, x + half_w, z - half_w,
                                     z + half_w);
            if (top > floor) floor = top;
        }
    }
    e_world_vol_begin_rect(&it, w, x - half_w, x + half_w, z - half_w, z + half_w);
    while ((v = e_world_vol_next(&it)) != NULL) {
        e_fx bot, top;
        if (!(v->flags & E_VOL_BLOCKS) ||
            !e_world_vol_span(v, x - half_w, x + half_w, z - half_w, z + half_w, &bot, &top))
            continue;
        if (top <= limit && top > floor) floor = top;
    }
    return floor;
}

e_fx e_world_floor_under(const e_world *w, e_fx x, e_fx z, e_fx half_w)
{
    return floor_below(w, x, z, half_w, E_FX_MAX);
}

e_fx e_world_floor_at(const e_world *w, e_fx x, e_fx z, e_fx half_w, e_fx y)
{
    return floor_below(w, x, z, half_w, y + E_STEP_MAX);
}

/* Lowest bottom of a blocking volume at or above `head` over the footprint;
 * E_FX_MAX when there is none. */
static e_fx ceiling_above(const e_world *w, e_fx x, e_fx z, e_fx half_w, e_fx head)
{
    e_fx c = E_FX_MAX;
    e_vol_iter it;
    const e_volume *v;
    e_world_vol_begin_rect(&it, w, x - half_w, x + half_w, z - half_w, z + half_w);
    while ((v = e_world_vol_next(&it)) != NULL) {
        e_fx bot, top;
        if (!(v->flags & E_VOL_BLOCKS) ||
            !e_world_vol_span(v, x - half_w, x + half_w, z - half_w, z + half_w, &bot, &top))
            continue;
        if (bot >= head && bot < c) c = bot;
    }
    return c;
}

/* ------------------------------------------------------------------------- */
/* Movement                                                                  */
/* ------------------------------------------------------------------------- */

/* Result of scanning a footprint. */
typedef struct {
    e_fx floor;           /* highest top among the non-blocking cells and volumes */
    int blocked;          /* something blocks */
    e_fx lo, hi;          /* lowest and highest coordinate of the blocking things
                             along the axis (inside the footprint's band) */
} e_scan;

/* Scans the footprint [x0, x1) x [z0, z1) of a body whose feet are at `feet`
 * and `height` tall. A cell blocks when it is the border or its top within the
 * footprint is above feet + E_STEP_MAX, or above the feet for a steep cell. A
 * blocking volume is ignored when its bottom is at or above the head, blocks
 * when its top is above feet + E_STEP_MAX, else is a floor. lo / hi are along
 * X (axis_z == 0) or Z (axis_z == 1). */
static e_scan scan_footprint(const e_world *w, e_fx x0, e_fx x1, e_fx z0, e_fx z1, e_fx feet,
                             e_fx height, int axis_z)
{
    int cx0 = e_world_cell_coord(x0), cx1 = e_world_cell_coord(x1 - 1);
    int cz0 = e_world_cell_coord(z0), cz1 = e_world_cell_coord(z1 - 1);
    e_fx limit = feet + E_STEP_MAX;
    int cx, cz;
    e_vol_iter it;
    const e_volume *v;
    e_scan r;
    r.floor = E_FX_MIN;
    r.blocked = 0;
    r.lo = E_FX_MAX;
    r.hi = E_FX_MIN;
    for (cz = cz0; cz <= cz1; ++cz) {
        for (cx = cx0; cx <= cx1; ++cx) {
            const e_cell *c = e_world_cell(w, cx, cz);
            e_fx top = cell_top_over(w, cx, cz, c, x0, x1, z0, z1);
            if (c == &e_world_border_cell || top > limit ||
                ((c->flags & E_CELL_STEEP) && top > feet)) {
                e_fx k = (e_fx)(axis_z ? cz : cx) * E_CELL_SIZE;
                r.blocked = 1;
                r.lo = e_fxmin(r.lo, k);
                r.hi = e_fxmax(r.hi, k + E_CELL_SIZE);
            } else if (top > r.floor) {
                r.floor = top;
            }
        }
    }
    e_world_vol_begin_rect(&it, w, x0, x1, z0, z1);
    while ((v = e_world_vol_next(&it)) != NULL) {
        e_fx bot, top, mn, mx;
        if (!(v->flags & E_VOL_BLOCKS) || !e_world_vol_span(v, x0, x1, z0, z1, &bot, &top))
            continue;
        if (height > 0 && bot >= feet + height) continue; /* overhead: walk under it */
        if (top > limit) {
            if (!(axis_z ? e_world_vol_extent(v, 1, x0, x1, &mn, &mx)
                         : e_world_vol_extent(v, 0, z0, z1, &mn, &mx)))
                continue;
            r.blocked = 1;
            r.lo = e_fxmin(r.lo, mn);
            r.hi = e_fxmax(r.hi, mx);
        } else if (top > r.floor) {
            r.floor = top;
        }
    }
    return r;
}

/* Moves the body by d along one axis (0 = X, 1 = Z), stopping flush against
 * blocking cells, then steps up onto the floor it now covers. */
static void move_axis(const e_world *w, e_body *b, e_fx d, int axis_z)
{
    e_fx hw = b->half_w;
    e_fx *p = axis_z ? &b->z : &b->x;
    e_fx q = axis_z ? b->x : b->z;
    e_fx np = *p + d;
    e_scan s;

    if (d == 0) return;
    s = axis_z ? scan_footprint(w, q - hw, q + hw, np - hw, np + hw, b->y, b->height, 1)
               : scan_footprint(w, np - hw, np + hw, q - hw, q + hw, b->y, b->height, 0);
    if (s.blocked) {
        /* Flush against the first blocking cell or volume, never backwards. */
        if (d > 0) {
            np = e_fxmax(*p, e_fxmin(np, s.lo - hw));
        } else {
            np = e_fxmin(*p, e_fxmax(np, s.hi + hw));
        }
        s = axis_z ? scan_footprint(w, q - hw, q + hw, np - hw, np + hw, b->y, b->height, 1)
                   : scan_footprint(w, np - hw, np + hw, q - hw, q + hw, b->y, b->height, 0);
    }
    *p = np;
    if (s.floor > b->y) {
        b->y = s.floor;
        if (b->vy < 0) b->vy = 0;
        b->on_ground = 1;
    }
}

/* Gravity for dt seconds, then landing or sticking to the floor. was_ground:
 * the body stood on a floor before or during this move. */
static void move_vertical(const e_world *w, e_body *b, e_fx dt, int was_ground)
{
    e_fx vy0, floor, ny;

    vy0 = b->vy;
    b->vy -= e_fxmul(E_GRAVITY, dt);
    ny = b->y + e_fxmul(b->vy, dt);
    if (b->vy > 0 && b->height > 0) {
        /* A volume above the head stops the jump. */
        e_fx c = ceiling_above(w, b->x, b->z, b->half_w, b->y + b->height);
        if (ny + b->height > c) {
            ny = e_fxmax(b->y, c - b->height);
            b->vy = 0;
        }
    }
    floor = floor_below(w, b->x, b->z, b->half_w, b->y + E_STEP_MAX);
    if (ny <= floor || (was_ground && vy0 <= 0 && b->y - floor <= E_STEP_MAX)) {
        b->y = floor;
        b->vy = 0;
        b->on_ground = 1;
    } else {
        b->y = ny;
        b->on_ground = 0;
    }
}

void e_world_move_box(const e_world *w, e_body *b, e_fx dx, e_fx dz, e_fx dt)
{
    e_fx m = e_fxmax(e_fxabs(dx), e_fxabs(dz));
    int32_t n = (int32_t)((m + ((e_fx)1 << E_MOVE_SUBSTEP_SHIFT) - 1) >> E_MOVE_SUBSTEP_SHIFT);
    int was_ground = b->on_ground;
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
    move_vertical(w, b, dt, was_ground | b->on_ground);
}
