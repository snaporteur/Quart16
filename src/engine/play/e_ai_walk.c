/*
 * e_ai_walk.c - the walker brain and its per-frame reflex (e_ai.h, "Walker
 * brain").
 */
#include "e_ai_internal.h"

#include <string.h>

/* Unit steps of the E_AI_DIR_* directions, in cells (x east, z south). */
static const int8_t e_walk_dir_x[4] = { 0, -1, 0, 1 };
static const int8_t e_walk_dir_z[4] = { -1, 0, 1, 0 };

/* ------------------------------------------------------------------------- */
/* The ground                                                                */
/* ------------------------------------------------------------------------- */

/* Highest surface at the centre of cell (cx, cz): the cell top, or an object's
 * blocking volume over it (a building). */
static e_fx e_walk_top(const e_world *w, int cx, int cz)
{
    return e_world_height_at(w, e_ai_cell_centre(cx), e_ai_cell_centre(cz));
}

int e_ai__walkable(const struct e_ai *ai, const e_world *w, int cx, int cz)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    return e_ai__listed(ai->cfg->walk_grounds, ai->cfg->nwalk_grounds, c->ground) &&
           !(c->flags & (E_CELL_SOLID | E_CELL_WATER)) &&
           e_walk_top(w, cx, cz) <= e_cell_top(c) + E_STEP_MAX;
}

int e_ai_walkable(e_engine *e, int cx, int cz)
{
    const struct e_ai *ai = e_ai__module(e);
    return ai != NULL && e_ai__walkable(ai, e_engine_world(e), cx, cz);
}

/* A cell an actor cannot walk into from floor height y. */
static int e_walk_blocked(const e_world *w, int cx, int cz, e_fx y)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    return (c->flags & (E_CELL_SOLID | E_CELL_WATER)) || e_walk_top(w, cx, cz) > y + E_STEP_MAX;
}

/* ------------------------------------------------------------------------- */
/* Decisions                                                                 */
/* ------------------------------------------------------------------------- */

/* What one decision works with. */
typedef struct e_walk_ctx {
    struct e_ai *ai;
    const e_world *w;
    e_actor *a;
} e_walk_ctx;

static int e_walk_ok(const e_walk_ctx *k, int cx, int cz)
{
    return e_ai__walkable(k->ai, k->w, cx, cz);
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

/* The nearest vehicle or player that frightens the actor, in *tx, *tz. */
static int e_walk_threat(e_engine *e, const struct e_ai *ai, const e_actor *a, e_fx *tx,
                         e_fx *tz)
{
    const e_ai_config *cfg = ai->cfg;
    const e_play *play = e_engine_play(e);
    const e_actor *p = e_actor_player(e);
    e_fx best = E_FX_MAX;
    int i, found = 0;
    for (i = 0; i < e_play__nvehicles(play); i++) {
        const e_vehicle *v = &play->vehicles->items[i];
        e_fx r, d2;
        if (!(v->flags & E_VEHICLE_ACTIVE)) {
            continue;
        }
        r = e_fxabs(v->speed) > E_FX_ONE ? cfg->flee_fast_dist : cfg->flee_vehicle_dist;
        d2 = e_ai__dist2(a->body.x, a->body.z, v->body.x, v->body.z);
        if (d2 < e_fxmul(r, r) && d2 < best) {
            best = d2;
            *tx = v->body.x;
            *tz = v->body.z;
            found = 1;
        }
    }
    /* The player on foot. */
    if (e_actor_alive(p) && !(p->flags & E_ACTOR_IN_VEHICLE) && p != a) {
        e_fx d2 = e_ai__dist2(a->body.x, a->body.z, p->body.x, p->body.z);
        if (d2 < e_fxmul(cfg->flee_player_dist, cfg->flee_player_dist) && d2 < best) {
            *tx = p->body.x;
            *tz = p->body.z;
            found = 1;
        }
    }
    return found;
}

/* The centre of the farthest walkable cell up to `ahead` cells from (cx, cz)
 * along dir (at least one, which must be walkable). */
static void e_walk_ahead(const e_walk_ctx *k, int cx, int cz, int dir, int ahead, e_fx *tx,
                         e_fx *tz)
{
    int n = 1;
    while (n < ahead && e_walk_ok(k, cx + e_walk_dir_x[dir] * (n + 1),
                                  cz + e_walk_dir_z[dir] * (n + 1))) {
        n++;
    }
    *tx = e_ai_cell_centre(cx + e_walk_dir_x[dir] * n);
    *tz = e_ai_cell_centre(cz + e_walk_dir_z[dir] * n);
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

/* A random walkable direction from (cx, cz) among `mask` (bit per direction)
 * that runs at least `min_run` cells, or -1. */
static int e_walk_pick_dir_run(const e_walk_ctx *k, int cx, int cz, unsigned mask, int min_run)
{
    int options[4], n = 0, d;
    for (d = 0; d < 4; d++) {
        if ((mask & (1u << d)) && e_walk_run_len(k, cx, cz, d, min_run) >= min_run) {
            options[n++] = d;
        }
    }
    return n > 0 ? options[e_ai__rand_below(k->ai, (uint32_t)n)] : -1;
}

/* A random walkable direction among `mask`, preferring the ones that lead
 * somewhere (E_AI_BRANCH_RUN cells) over the width of the pavement. */
static int e_walk_pick_dir(const e_walk_ctx *k, int cx, int cz, unsigned mask)
{
    int d = e_walk_pick_dir_run(k, cx, cz, mask, E_AI_BRANCH_RUN);
    return d >= 0 ? d : e_walk_pick_dir_run(k, cx, cz, mask, 1);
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
static void e_walk_return(const e_walk_ctx *k, int cx, int cz, int run)
{
    int r, i;
    k->a->brain.mode = E_AI_WALK_RETURN;
    for (r = 1; r <= k->ai->cfg->search_cells; r++) {
        for (i = -r; i <= r; i++) {
            /* The four sides of the ring. */
            const int xs[4] = { cx + i, cx + i, cx - r, cx + r };
            const int zs[4] = { cz - r, cz + r, cz + i, cz + i };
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

/* On a walkable cell: the next leg of the walk (or of the flight, with
 * flee = 1 and the threat at (hx, hz)). */
static void e_walk_plan_leg(const e_walk_ctx *k, int cx, int cz, int flee, e_fx hx, e_fx hz)
{
    const e_ai_config *cfg = k->ai->cfg;
    e_actor *a = k->a;
    e_actor_brain *br = &a->brain;
    int dir = br->arg & 3;
    e_fx ccx = e_ai_cell_centre(cx), ccz = e_ai_cell_centre(cz);
    int centred = e_ai__within(a->body.x, a->body.z, ccx, ccz, E_FX_FRAC(2, 5));
    int fwd_ok = e_walk_ok(k, cx + e_walk_dir_x[dir], cz + e_walk_dir_z[dir]);
    int want = dir;
    e_fx tx, tz;

    if (flee) {
        /* The walkable direction that leads farthest from the threat; keep the
         * current one while it does not lead towards it. */
        e_fx ax = a->body.x - hx, az = a->body.z - hz;
        e_fx best = E_FX_MIN;
        int d;
        want = -1;
        for (d = 0; d < 4; d++) {
            e_fx score;
            if (!e_walk_ok(k, cx + e_walk_dir_x[d], cz + e_walk_dir_z[d])) {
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
    } else if (!fwd_ok) {
        /* Corner or end of the pavement: to the centre first, then turn. */
        if (centred) {
            want = e_walk_pick_dir(k, cx, cz, 0xFu & ~(1u << dir) & ~(1u << ((dir + 2) & 3)));
            if (want < 0) {
                want = e_walk_pick_dir(k, cx, cz, 1u << ((dir + 2) & 3));
            }
            if (want < 0) {
                e_walk_wait(k, E_FX(2));
                return;
            }
        }
    } else if (centred && cfg->turn_odds != 0 &&
               e_ai__rand_below(k->ai, cfg->turn_odds) == 0) {
        /* Now and then, take a side branch. */
        int side = e_walk_pick_dir_run(k, cx, cz,
                                       0xFu & ~(1u << dir) & ~(1u << ((dir + 2) & 3)),
                                       E_AI_BRANCH_RUN);
        if (side >= 0) {
            want = side;
        }
    }

    if (want != dir && !centred) {
        /* A turn starts from the cell centre, never across a corner. */
        tx = ccx;
        tz = ccz;
    } else if (want == dir && !fwd_ok) {
        tx = ccx;
        tz = ccz;
    } else {
        e_walk_set_dir(br, want);
        e_walk_ahead(k, cx, cz, want, flee ? cfg->ahead_cells + 1 : cfg->ahead_cells, &tx,
                     &tz);
    }
    e_walk_to(a, tx, tz, flee ? E_FX_ONE : cfg->walk_move, flee);
}

void e_ai_think(e_engine *e, e_actor *a)
{
    struct e_ai *ai = e_ai__module(e);
    const e_ai_config *cfg;
    e_actor_brain *br = &a->brain;
    e_walk_ctx k;
    int cx = e_ai__cell(a->body.x), cz = e_ai__cell(a->body.z);
    int on_pavement, dir;
    e_fx hx, hz;

    if (ai == NULL) {
        return;
    }
    cfg = ai->cfg;
    k.ai = ai;
    k.w = e_engine_world(e);
    k.a = a;
    on_pavement = e_walk_ok(&k, cx, cz);
    /* Without a threat in sight, a fleeing walker runs on, away from a point
     * behind it along the direction it chose (not its heading, which still
     * faces the danger while it turns round after an alert). */
    dir = br->arg & 3;
    hx = a->body.x - e_walk_dir_x[dir] * E_FX(4);
    hz = a->body.z - e_walk_dir_z[dir] * E_FX(4);

    if (br->arg & E_AI_ALERTED) {
        /* e_ai_alert stored the danger point in the target. */
        hx = br->target_x;
        hz = br->target_z;
    }
    br->arg = (uint8_t)(br->arg & ~(E_AI_URGENT | E_AI_ALERTED));

    if (e_walk_threat(e, ai, a, &hx, &hz)) {
        e_ai__flee_until(ai, br, cfg->flee_time);
    }

    switch (br->mode) {
    case E_AI_WALK_FLEE:
        if (!e_walk_due(ai, br->timer)) {
            if (!on_pavement) {
                e_walk_return(&k, cx, cz, 1);
                br->mode = E_AI_WALK_FLEE;  /* still running */
            } else {
                e_walk_plan_leg(&k, cx, cz, 1, hx, hz);
            }
            return;
        }
        br->mode = E_AI_WALK_GO;
        break;
    case E_AI_WALK_WAIT:
        if (!e_walk_due(ai, br->timer)) {
            e_walk_clear_intent(&a->intent);
            return;
        }
        br->mode = E_AI_WALK_GO;
        break;
    case E_AI_WALK_NEW: {
        /* Start along the pavement, in a random direction. */
        int d = e_walk_pick_dir(&k, cx, cz, 0xFu);
        e_walk_set_dir(br, d >= 0 ? d : (int)e_ai__rand_below(ai, 4));
        br->mode = E_AI_WALK_GO;
        break;
    }
    default:
        break;
    }

    if (!on_pavement) {
        e_walk_return(&k, cx, cz, 0);
        return;
    }
    if (br->mode == E_AI_WALK_RETURN) {
        int d = e_walk_pick_dir(&k, cx, cz, 0xFu);
        if (d >= 0) {
            e_walk_set_dir(br, d);
        }
        br->mode = E_AI_WALK_GO;
    }
    if (cfg->pause_odds != 0 && e_ai__rand_below(ai, cfg->pause_odds) == 0) {
        e_walk_wait(&k, E_FX(1) + (e_fx)e_ai__rand_below(ai, (uint32_t)E_FX(2)));
        return;
    }
    e_walk_plan_leg(&k, cx, cz, 0, 0, 0);
}

void e_ai__reflex(e_engine *e, e_actor *a)
{
    const struct e_ai *ai = e_ai__module(e);
    const e_world *w = e_engine_world(e);
    e_vec3 f;
    e_fx reach;
    int cx, cz, px, pz, ok;
    if (a->brain.mode == E_AI_WALK_NEW) {
        a->brain.arg |= E_AI_URGENT;
        return;
    }
    if (a->intent.move <= 0) {
        return;
    }
    f = e_yaw_forward(a->heading);
    reach = E_FX_FRAC(9, 20) + e_fxmul(e_fxabs(a->speed), E_FX_FRAC(3, 20));
    cx = e_ai__cell(a->body.x);
    cz = e_ai__cell(a->body.z);
    px = e_ai__cell(a->body.x + e_fxmul(f.x, reach));
    pz = e_ai__cell(a->body.z + e_fxmul(f.z, reach));
    if (px == cx && pz == cz) {
        return;
    }
    if (e_ai__walkable(ai, w, cx, cz)) {
        ok = e_ai__walkable(ai, w, px, pz);
    } else {
        ok = !e_walk_blocked(w, px, pz, a->body.y);
    }
    if (!ok) {
        a->intent.move = 0;
        a->brain.arg |= E_AI_URGENT;
    }
}
