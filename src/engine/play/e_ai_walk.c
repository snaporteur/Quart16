/*
 * e_ai_walk.c - the walker brain and its per-frame reflex (e_ai.h, "Walker
 * brain").
 */
#include "e_ai_internal.h"

#include <string.h>

/* Unit steps of the E_AI_DIR_* directions, in cells (x east, z south). */
static const int8_t e_walk_dir_x[4] = { 0, -1, 0, 1 };
static const int8_t e_walk_dir_z[4] = { -1, 0, 1, 0 };

/* How far right of the middle of the cells it walks: two that meet pass. */
#define E_WALK_RIGHT   E_FX_FRAC(9, 20)
/* Near enough to the point of a cell where it turns. */
#define E_WALK_AT      E_FX_FRAC(2, 5)
/* Decisions without moving before it gives up its way. */
#define E_WALK_STUCK   4
/* Arrived at the point of an order; behind the actor it follows. */
#define E_WALK_ARRIVED E_FX_FRAC(3, 5)
#define E_WALK_BEHIND  E_FX(2)
/* It attacks what is this near to its heading. */
#define E_WALK_FACING  E_ANGLE_DEG(10)
/* How far it looks for a straight way, metres. */
#define E_WALK_LINE    16
/* An order of flight is carried out this far. */
#define E_WALK_AWAY    E_FX(20)

int e_ai_walkable(e_engine *e, int cx, int cz)
{
    return e_ai__walkable(e_engine_world(e), cx, cz);
}

/* A cell an actor cannot walk into from floor height y. */
static int e_walk_blocked(const e_world *w, int cx, int cz, e_fx y)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    return (c->flags & (E_CELL_SOLID | E_CELL_WATER)) ||
           e_world_height_at(w, e_ai_cell_centre(cx), e_ai_cell_centre(cz)) > y + E_STEP_MAX;
}

/* ------------------------------------------------------------------------- */
/* Decisions                                                                 */
/* ------------------------------------------------------------------------- */

/* What one decision works with. */
typedef struct e_walk_ctx {
    e_engine *e;
    struct e_ai *ai;
    const e_world *w;
    e_actor *a;
    e_ai_walker *me;
    int index;              /* of the actor */
    int cx, cz;             /* its cell */
} e_walk_ctx;

static int e_walk_ok(const e_walk_ctx *k, int cx, int cz)
{
    return e_ai__walkable(k->w, cx, cz);
}

static int e_walk_crossing(const e_walk_ctx *k, int cx, int cz)
{
    return (e_world_cell_at(k->w, cx, cz)->flags & E_CELL_CROSSING) != 0;
}

/* The current time of the AI's clock, in ticks. */
static uint16_t e_walk_now(const struct e_ai *ai)
{
    return E_AI_TICKS(ai->time);
}

/* 1 when the deadline has passed (wrap-around compare). */
static int e_walk_due(const struct e_ai *ai, uint16_t deadline)
{
    return (int16_t)(uint16_t)(deadline - e_walk_now(ai)) <= 0;
}

static uint16_t e_walk_deadline(const struct e_ai *ai, e_fx seconds)
{
    return (uint16_t)(e_walk_now(ai) + E_AI_TICKS(seconds));
}

static void e_walk_clear_intent(e_intent *it)
{
    memset(it, 0, sizeof(*it));
}

/* Writes the intent that walks the actor towards (tx, tz): turn towards it,
 * walk at `move` (slower when close), not at all while facing away. */
static void e_walk_to(e_actor *a, e_fx tx, e_fx tz, e_fx move, int run)
{
    e_fx dx = tx - a->body.x, dz = tz - a->body.z;
    e_fx dist = e_vec2_length(e_v2(dx, dz));
    int32_t err;
    e_intent *it = &a->intent;

    e_walk_clear_intent(it);
    a->brain.target_x = tx;
    a->brain.target_z = tz;
    if (dist < E_FX_FRAC(3, 20)) {
        return;
    }
    err = (int16_t)(e_angle)(e_ai__yaw_of(dx, dz) - a->heading);
    /* Full turn at 60 degrees of error: about the turn of one decision. */
    it->turn = e_fxclamp((e_fx)(((int64_t)err * E_FX_ONE) / E_ANGLE_DEG(60)), -E_FX_ONE,
                         E_FX_ONE);
    if (err > E_ANGLE_DEG(40) || err < -E_ANGLE_DEG(40)) {
        return;     /* turn on the spot first */
    }
    it->move = e_fxmin(move, e_fxmul(dist, E_FX_FRAC(4, 5)) + E_FX_FRAC(1, 10));
    if (run) {
        it->buttons = E_INTENT_RUN;
    }
}

/* Where it walks in cell (cx, cz) along dir: right of the middle. */
static void e_walk_point(int cx, int cz, int dir, e_fx *x, e_fx *z)
{
    *x = e_ai_cell_centre(cx) - e_walk_dir_z[dir] * E_WALK_RIGHT;
    *z = e_ai_cell_centre(cz) + e_walk_dir_x[dir] * E_WALK_RIGHT;
}

/* Walkable cells in a row from (cx, cz) along dir, not counting (cx, cz), up to
 * max. */
static int e_walk_run_len(const e_walk_ctx *k, int cx, int cz, int dir, int max)
{
    int n = 0;
    while (n < max && e_walk_ok(k, cx + e_walk_dir_x[dir] * (n + 1),
                                cz + e_walk_dir_z[dir] * (n + 1))) {
        n++;
    }
    return n;
}

/* A random walkable direction from its cell among `mask` (bit per direction)
 * that runs at least `min_run` cells, or -1. */
static int e_walk_pick_dir_run(const e_walk_ctx *k, unsigned mask, int min_run)
{
    int options[4], n = 0, d;
    for (d = 0; d < 4; d++) {
        if ((mask & (1u << d)) && e_walk_run_len(k, k->cx, k->cz, d, min_run) >= min_run) {
            options[n++] = d;
        }
    }
    return n > 0 ? options[e_ai__rand_below(k->ai, (uint32_t)n)] : -1;
}

/* A random walkable direction among `mask`, preferring the ones that lead
 * somewhere (E_AI_BRANCH_RUN cells) over the width of the pavement. */
static int e_walk_pick_dir(const e_walk_ctx *k, unsigned mask)
{
    int d = e_walk_pick_dir_run(k, mask, E_AI_BRANCH_RUN);
    return d >= 0 ? d : e_walk_pick_dir_run(k, mask, 1);
}

static void e_walk_set_dir(e_actor_brain *br, int dir)
{
    br->arg = (uint8_t)((br->arg & ~3u) | ((unsigned)dir & 3u));
}

void e_ai__flee_until(const struct e_ai *ai, e_actor_brain *br, e_fx seconds)
{
    uint16_t deadline = e_walk_deadline(ai, seconds);
    if (br->mode != E_AI_WALK_FLEE || (int16_t)(uint16_t)(deadline - br->timer) > 0) {
        br->timer = deadline;
    }
    br->mode = E_AI_WALK_FLEE;
}

static void e_walk_wait(const e_walk_ctx *k, e_fx seconds)
{
    e_walk_clear_intent(&k->a->intent);
    k->a->brain.mode = E_AI_WALK_WAIT;
    k->a->brain.timer = e_walk_deadline(k->ai, seconds);
}

/* Off the pavement: walk to the nearest walkable cell centre (rings of growing
 * radius around the cell), or wait. */
static void e_walk_return(const e_walk_ctx *k, int run)
{
    int r, i;
    k->a->brain.mode = E_AI_WALK_RETURN;
    for (r = 1; r <= k->ai->cfg->search_cells; r++) {
        for (i = -r; i <= r; i++) {
            /* The four sides of the ring. */
            const int xs[4] = { k->cx + i, k->cx + i, k->cx - r, k->cx + r };
            const int zs[4] = { k->cz - r, k->cz + r, k->cz + i, k->cz + i };
            int s;
            for (s = 0; s < 4; s++) {
                if (e_walk_ok(k, xs[s], zs[s])) {
                    e_walk_to(k->a, e_ai_cell_centre(xs[s]), e_ai_cell_centre(zs[s]),
                              k->ai->cfg->walk_move, run);
                    return;
                }
            }
        }
    }
    e_walk_wait(k, E_FX(2));
}

/* ------------------------------------------------------------------------- */
/* Crossings                                                                 */
/* ------------------------------------------------------------------------- */

/* 1 when no vehicle comes to the crossing that starts at cell (cx, cz) along
 * dir. A vehicle that waits lets the walker pass. */
static int e_walk_clear(const e_walk_ctx *k, int cx, int cz, int dir)
{
    /* The middle of a road of two lanes. */
    e_fx x = e_ai_cell_centre(cx) + e_walk_dir_x[dir] * E_FX(3);
    e_fx z = e_ai_cell_centre(cz) + e_walk_dir_z[dir] * E_FX(3);
    int i;
    for (i = 0; i < k->ai->nthreats; i++) {
        const e_ai_threat *t = &k->ai->threats[i];
        e_fx rx = x - t->v->body.x, rz = z - t->v->body.z;
        e_fx ahead, side, far = e_fxmul(e_fxabs(t->v->speed), E_FX(3)) + E_FX(5);
        if (rx > far || rx < -far || rz > far || rz < -far) {
            continue;
        }
        ahead = e_fxmul(rx, t->f.x) + e_fxmul(rz, t->f.z);
        side = e_fxabs(e_fxmul(rx, t->f.z) - e_fxmul(rz, t->f.x));
        if (ahead > -E_FX(2) && ahead < far && side < E_FX(6)) {
            return 0;
        }
    }
    return 1;
}

/* Before the step from its cell along dir: 1 when it may be taken. At the edge
 * of a crossing with cars coming, stands there and returns 0. */
static int e_walk_may_step(const e_walk_ctx *k, int dir)
{
    e_actor_brain *br = &k->a->brain;
    int nx = k->cx + e_walk_dir_x[dir], nz = k->cz + e_walk_dir_z[dir];
    if (!e_walk_crossing(k, nx, nz) || e_walk_crossing(k, k->cx, k->cz)) {
        br->arg = (uint8_t)(br->arg & ~E_AI_CROSS);
        return 1;
    }
    if (e_walk_clear(k, nx, nz, dir)) {
        br->arg |= E_AI_CROSS;
        return 1;
    }
    br->arg = (uint8_t)(br->arg & ~E_AI_CROSS);
    e_walk_clear_intent(&k->a->intent);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Legs                                                                      */
/* ------------------------------------------------------------------------- */

/* Walks from its cell along dir, up to `ahead` cells (the next one is walkable),
 * never past the edge of a crossing it is not on. */
static void e_walk_leg(const e_walk_ctx *k, int dir, int ahead, e_fx move, int run)
{
    int x = k->cx + e_walk_dir_x[dir], z = k->cz + e_walk_dir_z[dir], n = 1;
    int crossing = e_walk_crossing(k, x, z);
    e_fx tx, tz;
    e_walk_set_dir(&k->a->brain, dir);
    while (n < ahead) {
        int nx = x + e_walk_dir_x[dir], nz = z + e_walk_dir_z[dir];
        if (!e_walk_ok(k, nx, nz) || (!run && !crossing && e_walk_crossing(k, nx, nz))) {
            break;
        }
        x = nx;
        z = nz;
        n++;
    }
    e_walk_point(x, z, dir, &tx, &tz);
    e_walk_to(k->a, tx, tz, move, run);
}

/* The flight from (hx, hz), on walkable cells: the direction that leads farthest
 * from it; the current one is kept while it does not lead towards it. */
static void e_walk_flee(const e_walk_ctx *k, e_fx hx, e_fx hz)
{
    e_actor *a = k->a;
    int dir = a->brain.arg & 3, want = -1, d;
    e_fx ax = a->body.x - hx, az = a->body.z - hz, best = E_FX_MIN;
    for (d = 0; d < 4; d++) {
        e_fx score;
        if (!e_walk_ok(k, k->cx + e_walk_dir_x[d], k->cz + e_walk_dir_z[d])) {
            continue;
        }
        score = e_walk_dir_x[d] * ax + e_walk_dir_z[d] * az;
        if (d == dir && score >= 0) {
            score = E_FX_MAX;
        }
        if (score > best) {
            best = score;
            want = d;
        }
    }
    if (want < 0) {
        /* No pavement around: just run away. */
        e_vec2 away = e_vec2_normalize(e_v2(ax, az));
        e_walk_to(a, a->body.x + 4 * away.x, a->body.z + 4 * away.y, E_FX_ONE, 1);
        return;
    }
    if (want != dir &&
        !e_ai__within(a->body.x, a->body.z, e_ai_cell_centre(k->cx), e_ai_cell_centre(k->cz),
                      E_FX_FRAC(13, 20))) {
        /* A turn starts from the middle of the cell, never across a corner. */
        e_walk_to(a, e_ai_cell_centre(k->cx), e_ai_cell_centre(k->cz), E_FX_ONE, 1);
        return;
    }
    e_walk_leg(k, want, k->ai->cfg->ahead_cells + 1, E_FX_ONE, 1);
}

/* The next leg of a stroll. */
static void e_walk_stroll(const e_walk_ctx *k)
{
    const e_ai_config *cfg = k->ai->cfg;
    e_actor *a = k->a;
    e_actor_brain *br = &a->brain;
    int dir = br->arg & 3, want = dir, at;
    int fwd_ok = e_walk_ok(k, k->cx + e_walk_dir_x[dir], k->cz + e_walk_dir_z[dir]);
    int crossing = e_walk_crossing(k, k->cx, k->cz);
    const unsigned sides = 0xFu & ~(1u << dir) & ~(1u << ((dir + 2) & 3));
    e_fx px, pz;

    e_walk_point(k->cx, k->cz, dir, &px, &pz);
    at = e_ai__within(a->body.x, a->body.z, px, pz, E_WALK_AT);
    if (!fwd_ok) {
        /* Corner or end of the pavement: to the point first, then turn. */
        if (!at) {
            e_walk_to(a, px, pz, cfg->walk_move, 0);
            return;
        }
        want = e_walk_pick_dir(k, sides);
        if (want < 0) {
            want = e_walk_pick_dir(k, 1u << ((dir + 2) & 3));
        }
        if (want < 0) {
            e_walk_wait(k, E_FX(2));
            return;
        }
    } else if (at && !crossing && cfg->turn_odds != 0 &&
               e_ai__rand_below(k->ai, cfg->turn_odds) == 0) {
        /* Now and then, take a side branch. */
        int side = e_walk_pick_dir_run(k, sides, E_AI_BRANCH_RUN);
        if (side >= 0) {
            want = side;
        }
    }
    if (!e_walk_may_step(k, want)) {
        e_walk_set_dir(br, want);
        if (br->mode != E_AI_WALK_CROSS) {
            br->mode = E_AI_WALK_CROSS;
            br->timer = e_walk_deadline(k->ai, cfg->cross_time);
        } else if (e_walk_due(k->ai, br->timer)) {
            /* Too long: somewhere else. */
            int d = e_walk_pick_dir(k, 0xFu & ~(1u << want));
            br->mode = E_AI_WALK_GO;
            if (d >= 0 && !e_walk_crossing(k, k->cx + e_walk_dir_x[d], k->cz + e_walk_dir_z[d])) {
                e_walk_set_dir(br, d);
            }
        }
        return;
    }
    br->mode = E_AI_WALK_GO;
    e_walk_leg(k, want, cfg->ahead_cells, cfg->walk_move, 0);
}

/* ------------------------------------------------------------------------- */
/* Paths                                                                     */
/* ------------------------------------------------------------------------- */

static int e_walk_step_dir(const e_ai_walker *w, int s)
{
    return (w->steps[s >> 2] >> ((s & 3) * 2)) & 3;
}

/* The next leg of the way found. Returns 0 at its end, or when the walker is not
 * on it any more. */
static int e_walk_follow_path(const e_walk_ctx *k, e_fx move, int run, int anywhere)
{
    e_ai_walker *me = k->me;
    int s, x, z, dir, n;
    e_fx tx, tz;
    if (me->path != E_AI_PATH_READY) {
        return 0;
    }
    /* The steps done since the last decision. */
    for (s = me->step, x = me->cx, z = me->cz; x != k->cx || z != k->cz; s++) {
        if (s >= me->nsteps || s > me->step + 4) {
            me->path = E_AI_PATH_NONE;
            return 0;
        }
        dir = e_walk_step_dir(me, s);
        x += e_walk_dir_x[dir];
        z += e_walk_dir_z[dir];
    }
    me->step = (uint8_t)s;
    me->cx = (int16_t)k->cx;
    me->cz = (int16_t)k->cz;
    if (s >= me->nsteps) {
        me->path = E_AI_PATH_NONE;
        return 0;
    }
    dir = e_walk_step_dir(me, s);
    if (dir != (k->a->brain.arg & 3)) {
        /* A turn starts from the point of the cell, never across a corner. */
        e_walk_point(k->cx, k->cz, k->a->brain.arg & 3, &tx, &tz);
        if (s > 0 && e_walk_step_dir(me, s - 1) == (k->a->brain.arg & 3) &&
            !e_ai__within(k->a->body.x, k->a->body.z, tx, tz, E_WALK_AT)) {
            e_walk_to(k->a, tx, tz, move, run);
            return 1;
        }
        e_walk_set_dir(&k->a->brain, dir);
    }
    if (!run && !e_walk_may_step(k, dir)) {
        return 1;       /* it waits at the crossing */
    }
    if (!e_ai__passable(k->w, k->cx + e_walk_dir_x[dir], k->cz + e_walk_dir_z[dir], k->cx, k->cz,
                        anywhere)) {
        me->path = E_AI_PATH_NONE;
        return 0;
    }
    /* As far as it goes straight, and not into the next crossing. */
    x = k->cx;
    z = k->cz;
    for (n = 0; n < k->ai->cfg->ahead_cells && s + n < me->nsteps &&
                e_walk_step_dir(me, s + n) == dir; n++) {
        int nx = x + e_walk_dir_x[dir], nz = z + e_walk_dir_z[dir];
        if (n > 0 && !run && e_walk_crossing(k, nx, nz) && !e_walk_crossing(k, x, z)) {
            break;
        }
        x = nx;
        z = nz;
    }
    e_walk_point(x, z, dir, &tx, &tz);
    e_walk_to(k->a, tx, tz, move, run);
    return 1;
}

/* Asks for a way to a random place of the neighbourhood. */
static void e_walk_start_trip(const e_walk_ctx *k)
{
    int x = k->cx + (int)e_ai__rand_below(k->ai, E_AI_PATH_SIDE) - E_AI_PATH_SIDE / 2;
    int z = k->cz + (int)e_ai__rand_below(k->ai, E_AI_PATH_SIDE) - E_AI_PATH_SIDE / 2;
    if (e_walk_ok(k, x, z) && !e_walk_crossing(k, x, z)) {
        (void)e_ai__path_request(k->e, k->index, x, z, 0);
    }
}

/* Counts the decisions made without moving while it wanted to; 1 when there were
 * too many. */
static int e_walk_stuck(const e_walk_ctx *k)
{
    e_ai_walker *me = k->me;
    uint16_t x = (uint16_t)((uint32_t)k->a->body.x >> 12);      /* 1/16 m */
    uint16_t z = (uint16_t)((uint32_t)k->a->body.z >> 12);
    int16_t dx = (int16_t)(uint16_t)(x - me->last_x), dz = (int16_t)(uint16_t)(z - me->last_z);
    if (k->a->intent.move <= 0 || dx > 2 || dx < -2 || dz > 2 || dz < -2) {
        me->last_x = x;
        me->last_z = z;
        me->stuck = 0;
        return 0;
    }
    if (++me->stuck < E_WALK_STUCK) {
        return 0;
    }
    me->stuck = 0;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Orders                                                                    */
/* ------------------------------------------------------------------------- */

/* 1 when it can walk straight to (x, z), up to E_WALK_LINE metres away. */
static int e_walk_line(const e_walk_ctx *k, e_fx x, e_fx z)
{
    e_fx dx = x - k->a->body.x, dz = z - k->a->body.z;
    int px = k->cx, pz = k->cz, i;
    if (!e_ai__within(dx, dz, 0, 0, E_FX(E_WALK_LINE))) {
        return 0;
    }
    for (i = 1; i <= E_WALK_LINE; i++) {
        int cx = e_ai__cell(k->a->body.x + (e_fx)(((int64_t)dx * i) / E_WALK_LINE));
        int cz = e_ai__cell(k->a->body.z + (e_fx)(((int64_t)dz * i) / E_WALK_LINE));
        if (cx == px && cz == pz) {
            continue;
        }
        /* Across a corner, both sides must be free. */
        if (!e_ai__passable(k->w, cx, cz, px, pz, 1) ||
            (cx != px && cz != pz && (!e_ai__passable(k->w, cx, pz, px, pz, 1) ||
                                      !e_ai__passable(k->w, px, cz, px, pz, 1)))) {
            return 0;
        }
        px = cx;
        pz = cz;
    }
    return 1;
}

/* Walks to (x, z) by the pavements, or anywhere; 1 once there. */
static int e_walk_go(const e_walk_ctx *k, e_fx x, e_fx z, e_fx close)
{
    e_ai_walker *me = k->me;
    int run = (me->flags & E_AI_ORDER_RUN) != 0, any = (me->flags & E_AI_ORDER_ANYWHERE) != 0;
    e_fx move = run ? E_FX_ONE : k->ai->cfg->walk_move;
    int gx = e_ai__cell(x), gz = e_ai__cell(z);
    int dx = gx - k->cx, dz = gz - k->cz;
    if (e_ai__within(k->a->body.x, k->a->body.z, x, z, close)) {
        e_walk_clear_intent(&k->a->intent);
        me->path = E_AI_PATH_NONE;
        return 1;
    }
    k->a->brain.mode = E_AI_WALK_ORDER;
    /* The next cell or its own, or nothing in the way: straight there. */
    if (((dx == 0 || dz == 0) && dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1 &&
         !e_walk_blocked(k->w, gx, gz, k->a->body.y)) ||
        ((any || !e_walk_ok(k, gx, gz)) && e_walk_line(k, x, z))) {
        me->path = E_AI_PATH_NONE;
        e_walk_to(k->a, x, z, move, run);
        return 0;
    }
    if (e_walk_follow_path(k, move, run, any)) {
        return 0;
    }
    if (me->path == E_AI_PATH_NONE_THERE) {
        if (++me->tries >= 3) {
            me->state = E_AI_ORDER_FAILED;
        }
        me->path = E_AI_PATH_NONE;
    }
    e_walk_clear_intent(&k->a->intent);
    if (me->path == E_AI_PATH_NONE && me->state != E_AI_ORDER_FAILED) {
        (void)e_ai__path_request(k->e, k->index, gx, gz, any);
    }
    return 0;
}

/* The place of an actor, or of its vehicle. */
static void e_walk_place(e_engine *e, const e_actor *t, e_fx *x, e_fx *z)
{
    const e_body *b = &t->body;
    if ((t->flags & E_ACTOR_IN_VEHICLE) && t->vehicle >= 0) {
        b = &e_engine_play(e)->vehicles->items[t->vehicle].body;
    }
    *x = b->x;
    *z = b->z;
}

/* Goes to a place that moves. */
static void e_walk_pursue(const e_walk_ctx *k, e_fx x, e_fx z)
{
    e_ai_walker *me = k->me;
    /* It moved: the way is out of date. */
    int moved = !e_ai__within(x, z, me->x, me->z, E_FX(4));
    if (moved && me->path != E_AI_PATH_WAIT) {
        me->path = E_AI_PATH_NONE;
    }
    if (moved) {
        me->x = x;
        me->z = z;
    }
    me->tries = 0;      /* the actor it follows may come back in reach */
    (void)e_walk_go(k, x, z, E_WALK_BEHIND);
}

/* Faces (x, z), and attacks while it does. */
static void e_walk_aim(const struct e_ai *ai, e_actor *a, e_fx x, e_fx z)
{
    int32_t err = (int16_t)(e_angle)(e_ai__yaw_of(x - a->body.x, z - a->body.z) - a->heading);
    e_walk_clear_intent(&a->intent);
    a->intent.turn = e_fxclamp((e_fx)(((int64_t)err * E_FX_ONE) / E_ANGLE_DEG(30)), -E_FX_ONE,
                               E_FX_ONE);
    if (err < E_WALK_FACING && err > -E_WALK_FACING) {
        a->intent.buttons = ai->cfg->attack_buttons;
    }
}

/* 1 when nothing of the world stands between the chests of two actors. */
static int e_walk_sees(const e_walk_ctx *k, const e_actor *t)
{
    const e_body *a = &k->a->body, *b = &t->body;
    return !e_world_raycast(k->w, e_v3(a->x, a->y + a->height - a->height / 4, a->z),
                            e_v3(b->x, b->y + b->height - b->height / 4, b->z), NULL);
}

/* Carries out an attack. */
static void e_walk_attack(const e_walk_ctx *k)
{
    e_ai_walker *me = k->me;
    e_actor_brain *br = &k->a->brain;
    const e_actor *t = e_actor_get(k->e, me->target);
    const int aiming = (br->arg & E_AI_AIMING) != 0;
    e_fx x, z, range;
    br->mode = E_AI_WALK_ORDER;
    br->arg = (uint8_t)(br->arg & ~E_AI_AIMING);
    if (!e_actor_alive(t)) {
        me->state = t == NULL ? E_AI_ORDER_FAILED : E_AI_ORDER_DONE;
        e_walk_clear_intent(&k->a->intent);
        return;
    }
    e_walk_place(k->e, t, &x, &z);
    range = k->ai->cfg->attack_range(k->e, k->index);
    if (!aiming) {
        range -= range / 4;     /* a target that moves stays in reach */
    }
    if (!(t->flags & E_ACTOR_IN_VEHICLE) &&
        e_ai__within(k->a->body.x, k->a->body.z, x, z, range) && e_walk_sees(k, t)) {
        br->arg |= E_AI_AIMING;
        me->path = E_AI_PATH_NONE;
        e_walk_aim(k->ai, k->a, x, z);
        return;
    }
    e_walk_pursue(k, x, z);
}

/* Carries out the order of the walker. */
static void e_walk_obey(const e_walk_ctx *k)
{
    e_ai_walker *me = k->me;
    const e_actor *t;
    e_fx x, z;
    if (me->state != E_AI_ORDER_BUSY || me->order == E_AI_ORDER_STAY) {
        e_walk_clear_intent(&k->a->intent);
        k->a->brain.mode = E_AI_WALK_ORDER;
        return;
    }
    switch (me->order) {
    case E_AI_ORDER_GOTO:
        if (e_walk_go(k, me->x, me->z, E_WALK_ARRIVED)) {
            me->state = E_AI_ORDER_DONE;
        }
        break;
    case E_AI_ORDER_FOLLOW:
        t = e_actor_get(k->e, me->target);
        if (!e_actor_alive(t)) {
            me->state = E_AI_ORDER_FAILED;
            e_walk_clear_intent(&k->a->intent);
            break;
        }
        e_walk_place(k->e, t, &x, &z);
        e_walk_pursue(k, x, z);
        break;
    case E_AI_ORDER_ATTACK:
        e_walk_attack(k);
        break;
    default:    /* E_AI_ORDER_FLEE */
        if (!e_ai__within(k->a->body.x, k->a->body.z, me->x, me->z, E_WALK_AWAY)) {
            me->state = E_AI_ORDER_DONE;
            e_walk_clear_intent(&k->a->intent);
        } else if (e_walk_ok(k, k->cx, k->cz)) {
            k->a->brain.mode = E_AI_WALK_ORDER;
            e_walk_flee(k, me->x, me->z);
        } else {
            e_walk_return(k, 1);
            k->a->brain.mode = E_AI_WALK_ORDER;
        }
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* Threats                                                                   */
/* ------------------------------------------------------------------------- */

/* A step aside from the way of a vehicle, forwards or backwards. */
static void e_walk_dodge(const e_walk_ctx *k, const e_ai_threat *t)
{
    e_actor *a = k->a;
    e_fx x = a->body.x - t->v->body.x, z = a->body.z - t->v->body.z;
    /* The left of the vehicle is (f.z, -f.x). */
    e_fx side = e_fxmul(x, t->f.z) - e_fxmul(z, t->f.x);
    e_fx lx = side >= 0 ? t->f.z : -t->f.z, lz = side >= 0 ? -t->f.x : t->f.x;
    e_vec3 f = e_yaw_forward(a->heading);
    e_fx along;
    if (e_walk_blocked(k->w, e_ai__cell(a->body.x + 2 * lx), e_ai__cell(a->body.z + 2 * lz),
                       a->body.y)) {
        lx = -lx;
        lz = -lz;
    }
    if (a->brain.mode != E_AI_WALK_DODGE && k->ai->cfg->freeze_odds != 0 &&
        e_ai__rand_below(k->ai, k->ai->cfg->freeze_odds) == 0) {
        /* Too scared to move. */
        a->brain.mode = E_AI_WALK_DODGE;
        a->brain.timer = e_walk_deadline(k->ai, k->ai->cfg->dodge_time);
        a->brain.arg |= E_AI_FROZEN;
        e_walk_clear_intent(&a->intent);
        return;
    }
    a->brain.mode = E_AI_WALK_DODGE;
    a->brain.arg = (uint8_t)(a->brain.arg & ~E_AI_FROZEN);
    a->brain.timer = e_walk_deadline(k->ai, E_FX_FRAC(4, 5));
    along = e_fxmul(f.x, lx) + e_fxmul(f.z, lz);
    e_walk_to(a, a->body.x + 3 * lx, a->body.z + 3 * lz, E_FX_ONE, 1);
    if (along < -E_FX_FRAC(1, 4)) {
        /* Backwards is sooner than turning round. */
        a->intent.move = -E_FX_ONE;
        a->intent.turn = 0;
    } else {
        a->intent.move = E_FX_ONE;
    }
    a->intent.buttons = E_INTENT_RUN;
    k->me->path = E_AI_PATH_NONE;
}

/* 1 when the player on foot frightens the actor; its place in *x, *z. */
static int e_walk_player_near(const e_walk_ctx *k, e_fx *x, e_fx *z)
{
    const e_actor *p;
    if (k->ai->cfg->flee_player_dist == 0) {
        return 0;
    }
    p = e_actor_player(k->e);
    if (!e_actor_alive(p) || (p->flags & E_ACTOR_IN_VEHICLE) || p == k->a ||
        !e_ai__within(k->a->body.x, k->a->body.z, p->body.x, p->body.z,
                      k->ai->cfg->flee_player_dist)) {
        return 0;
    }
    *x = p->body.x;
    *z = p->body.z;
    return 1;
}

/* Reacts to what threatens the walker. Returns 1 when that decided. */
static int e_walk_react(const e_walk_ctx *k)
{
    const struct e_ai *ai = k->ai;
    e_actor *a = k->a;
    e_actor_brain *br = &a->brain;
    const e_ai_threat *from = NULL;
    const int shaken = (br->arg & E_AI_SHAKEN) != 0;
    /* Without a threat in sight, a fleeing walker runs on, away from a point
     * behind it along the direction it chose (not its heading, which still
     * faces the danger while it turns round after an alert). */
    int dir = br->arg & 3, threat;
    e_fx hx = a->body.x - e_walk_dir_x[dir] * E_FX(4);
    e_fx hz = a->body.z - e_walk_dir_z[dir] * E_FX(4);

    if (br->arg & E_AI_ALERTED) {
        /* e_ai_alert stored the danger point in the target. */
        hx = br->target_x;
        hz = br->target_z;
    }
    br->arg = (uint8_t)(br->arg & ~(E_AI_URGENT | E_AI_ALERTED));

    threat = e_ai__threat_of(k->e, a, &from);
    if (threat == E_AI_HIT_SOON &&
        !(br->mode == E_AI_WALK_DODGE && (br->arg & E_AI_FROZEN) && !e_walk_due(ai, br->timer))) {
        if (!from->traffic || br->mode == E_AI_WALK_FLEE) {
            br->arg |= E_AI_SHAKEN;
        }
        e_walk_dodge(k, from);
        return 1;
    }
    if (br->mode == E_AI_WALK_DODGE) {
        if (!e_walk_due(ai, br->timer)) {
            return 1;       /* finish the step */
        }
        br->mode = E_AI_WALK_GO;
        br->arg = (uint8_t)(br->arg & ~(E_AI_FROZEN | E_AI_SHAKEN));
        if (shaken) {
            /* That was not the traffic: it does not stay to see the rest. */
            e_ai__flee_until(ai, br, ai->cfg->flee_time);
        }
    }
    if (threat == E_AI_CHASED) {
        hx = from->v->body.x;
        hz = from->v->body.z;
        e_ai__flee_until(ai, br, ai->cfg->flee_time);
    } else if (e_walk_player_near(k, &hx, &hz)) {
        e_ai__flee_until(ai, br, ai->cfg->flee_time);
    }
    if (br->mode != E_AI_WALK_FLEE) {
        return 0;
    }
    k->me->path = E_AI_PATH_NONE;
    if (e_walk_due(ai, br->timer)) {
        br->mode = E_AI_WALK_GO;
        return 0;
    }
    if (e_walk_ok(k, k->cx, k->cz)) {
        e_walk_flee(k, hx, hz);
    } else {
        e_walk_return(k, 1);
        br->mode = E_AI_WALK_FLEE;  /* still running */
    }
    return 1;
}

/* ------------------------------------------------------------------------- */

void e_ai_think(e_engine *e, e_actor *a)
{
    struct e_ai *ai = e_ai__module(e);
    const e_ai_config *cfg;
    e_actor_brain *br = &a->brain;
    e_walk_ctx k;
    int d;

    if (ai == NULL) {
        return;
    }
    cfg = ai->cfg;
    k.e = e;
    k.ai = ai;
    k.w = e_engine_world(e);
    k.a = a;
    k.index = (int)(a - e_engine_play(e)->actors->items);
    k.me = &ai->walkers[k.index];
    k.cx = e_ai__cell(a->body.x);
    k.cz = e_ai__cell(a->body.z);

    if (k.me->flags & E_AI_ORDER_CALM) {
        br->arg = (uint8_t)(br->arg & ~(E_AI_URGENT | E_AI_ALERTED));
    } else if (e_walk_react(&k)) {
        return;
    }
    if (e_walk_stuck(&k)) {
        /* Something that is not in the cells stands there: the other way. */
        k.me->path = E_AI_PATH_NONE;
        if (k.me->order == E_AI_ORDER_WANDER) {
            d = e_walk_pick_dir(&k, 0xFu & ~(1u << (br->arg & 3)));
            if (d >= 0) {
                e_walk_set_dir(br, d);
            }
        }
    }
    if (k.me->order != E_AI_ORDER_WANDER) {
        e_walk_obey(&k);
        return;
    }

    switch (br->mode) {
    case E_AI_WALK_WAIT:
        if (!e_walk_due(ai, br->timer)) {
            e_walk_clear_intent(&a->intent);
            return;
        }
        br->mode = E_AI_WALK_GO;
        break;
    case E_AI_WALK_NEW:
        /* Start along the pavement, in a random direction. */
        d = e_walk_pick_dir(&k, 0xFu);
        e_walk_set_dir(br, d >= 0 ? d : (int)e_ai__rand_below(ai, 4));
        br->mode = E_AI_WALK_GO;
        break;
    default:
        break;
    }

    if (!e_walk_ok(&k, k.cx, k.cz)) {
        k.me->path = E_AI_PATH_NONE;
        e_walk_return(&k, 0);
        return;
    }
    if (br->mode == E_AI_WALK_RETURN) {
        d = e_walk_pick_dir(&k, 0xFu);
        if (d >= 0) {
            e_walk_set_dir(br, d);
        }
        br->mode = E_AI_WALK_GO;
    }
    if (cfg->pause_odds != 0 && br->mode == E_AI_WALK_GO && !e_walk_crossing(&k, k.cx, k.cz) &&
        e_ai__rand_below(ai, cfg->pause_odds) == 0) {
        e_walk_wait(&k, E_FX(1) + (e_fx)e_ai__rand_below(ai, (uint32_t)E_FX(2)));
        if (k.me->path == E_AI_PATH_NONE || k.me->path == E_AI_PATH_NONE_THERE) {
            k.me->path = E_AI_PATH_NONE;
            e_walk_start_trip(&k);  /* where next? */
        }
        return;
    }
    if (e_walk_follow_path(&k, cfg->walk_move, 0, 0)) {
        br->mode = E_AI_WALK_GO;
        return;
    }
    e_walk_stroll(&k);
}

void e_ai__reflex(e_engine *e, e_actor *a, const e_ai_walker *me)
{
    const e_world *w = e_engine_world(e);
    const e_ai_threat *from;
    const e_cell *here, *next;
    e_vec3 f;
    e_fx reach;
    int cx, cz, px, pz, ok;
    if (a->brain.mode == E_AI_WALK_NEW) {
        a->brain.arg |= E_AI_URGENT;
        return;
    }
    if (a->brain.mode == E_AI_WALK_ORDER && (a->brain.arg & E_AI_AIMING)) {
        /* An attacker faces its target all the time, and stops with it. */
        const e_actor *t = e_actor_get(e, me->target);
        if (e_actor_alive(t) && !(t->flags & E_ACTOR_IN_VEHICLE)) {
            e_walk_aim(e_ai__module(e), a, t->body.x, t->body.z);
        } else {
            e_walk_clear_intent(&a->intent);
            a->brain.arg |= E_AI_URGENT;
        }
        return;
    }
    if (!(me->flags & E_AI_ORDER_CALM) && a->brain.mode != E_AI_WALK_DODGE &&
        a->brain.mode != E_AI_WALK_FLEE && e_ai__threat_of(e, a, &from) != E_AI_SAFE) {
        a->brain.arg |= E_AI_URGENT;
    }
    if (a->intent.move <= 0 || a->brain.mode == E_AI_WALK_DODGE) {
        return;
    }
    f = e_yaw_forward(a->heading);
    reach = E_FX_FRAC(9, 20) + e_fxmul(e_fxabs(a->speed), E_FX_FRAC(3, 20));
    cx = e_ai__cell(a->body.x);
    cz = e_ai__cell(a->body.z);
    px = e_ai__cell(a->body.x + e_fxmul(f.x, reach));
    pz = e_ai__cell(a->body.z + e_fxmul(f.z, reach));
    if ((px == cx && pz == cz) || (me->flags & E_AI_ORDER_ANYWHERE)) {
        return;
    }
    here = e_world_cell_at(w, cx, cz);
    next = e_world_cell_at(w, px, pz);
    if (here->flags & E_CELL_WALK) {
        /* Not onto a crossing either before it looked. */
        ok = (next->flags & E_CELL_WALK) &&
             (!(next->flags & E_CELL_CROSSING) || (here->flags & E_CELL_CROSSING) ||
              (a->brain.arg & E_AI_CROSS) || (a->intent.buttons & E_INTENT_RUN));
    } else {
        ok = !e_walk_blocked(w, px, pz, a->body.y);
    }
    if (!ok) {
        a->intent.move = 0;
        a->brain.arg |= E_AI_URGENT;
    }
}
