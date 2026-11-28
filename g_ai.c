/*
 * g_ai.c - pedestrian and driver brains, and the spawner (task T14).
 *
 * The behaviour, the brain fields and the constants are documented in g_ai.h.
 * In short, every frame g_ai_update:
 *   1. advances g_ai's clock (ticks of 1/32 s, for the brain deadlines);
 *   2. every G_AI_SPAWN_PERIOD frames runs the spawner: despawn far or long
 *      hidden AI characters and cars, then spawn at most one car (with its
 *      driver) and one pedestrian out of view;
 *   3. runs the pedestrian reflex (a one-cell probe ahead of each walking
 *      pedestrian; cuts the move before the road) and up to
 *      G_AI_URGENT_PER_FRAME urgent decisions;
 *   4. runs G_AI_THINKS_PER_FRAME decisions in round robin over the 12
 *      character slots and the 8 car slots.
 * A decision only writes intents (and the brain state); game.c applies them.
 *
 * Roads: the lanes are those of src/e_roads.h (T12): straight lanes, right
 * hand traffic, and a straight connector from the end of a lane to the start
 * of the next one across a node (always on road). Lane ids are stored as
 * uint16 in g_drive_brain (G_LANE_NONE = none).
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation,
 * no libc rand. File-local names use the g_ai_ prefix (see game.h). Static
 * RAM: the spawner and round-robin state below, about 40 bytes.
 */
#include "game.h"
#include "data.h"
#include "e_roads.h"

#include <string.h>

/* The ground value of sidewalk cells (e_cell.ground). The compiler emits it
 * in data.h; 1 is its place in the city's terrain materials, kept as a
 * fallback for data without it. */
#ifndef DATA_GROUND_SIDEWALK
#define DATA_GROUND_SIDEWALK 1
#endif

#ifndef DATA_GROUND_ROAD
#define DATA_GROUND_ROAD 0
#endif

/* Pedestrians use the pedestrian prefab when the data has one. */
#ifdef DATA_PREFAB_PEDESTRIAN
#define G_AI_PED_PREFAB DATA_PREFAB_PEDESTRIAN
#else
#define G_AI_PED_PREFAB DATA_PREFAB_PLAYER
#endif

/* Slots of the round robin: characters first, then cars. */
#define G_AI_SLOTS (G_MAX_CHARACTERS + G_MAX_VEHICLES)

/* g_ai's clock: e_fx seconds; a tick is 1/32 s (2^11 e_fx units). */
#define G_AI_TICK_SHIFT 11
#define G_AI_TICKS(sec_fx) ((uint16_t)((uint32_t)(sec_fx) >> G_AI_TICK_SHIFT))

/* Cells: 2 m (E_CELL_SHIFT). */
#define G_AI_HALF_CELL (E_CELL_SIZE / 2)

/* A side branch is a sidewalk that runs at least this many cells (a
 * sidewalk is 2 cells wide: its other row is not a branch). */
#define G_AI_BRANCH_RUN 3

/* Thinks without progress before a driver looks for its lane again. */
#define G_AI_STUCK_THINKS 40

typedef struct g_ai_state {
    uint32_t rng;                     /* xorshift32 state, never 0 */
    uint32_t time;                    /* e_fx seconds since g_ai_init (wraps) */
    uint32_t frame;                   /* g_ai_update calls */
    uint8_t  cursor;                  /* next round-robin slot */
    uint8_t  cars_work;               /* a car spawned once: g_vehicle works */
    uint8_t  hidden[G_AI_SLOTS];      /* spawner runs out of view, saturated */
} g_ai_state;

static g_ai_state g_ai_s;
static uint32_t g_ai_seed_value = G_AI_SEED;
static uint8_t g_ai_enabled = 1;

E_STATIC_ASSERT(G_AI_SLOTS <= 255, ai_slots_fit_in_the_cursor);
E_STATIC_ASSERT(sizeof(g_ai_state) <= 64, ai_state_is_small);

/* Unit steps of the G_AI_DIR_* directions, in cells (x east, z south). */
static const int8_t g_ai_dir_x[4] = { 0, -1, 0, 1 };
static const int8_t g_ai_dir_z[4] = { -1, 0, 1, 0 };

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static uint32_t g_ai_rand(void)
{
    uint32_t x = g_ai_s.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_ai_s.rng = x;
    return x;
}

/* A random number in [0, n) (no division). */
static uint32_t g_ai_rand_below(uint32_t n)
{
    return (uint32_t)(((uint64_t)g_ai_rand() * n) >> 32);
}

static uint16_t g_ai_now(void)
{
    return G_AI_TICKS(g_ai_s.time);
}

/* 1 when the deadline has passed (wrap-around compare). */
static int g_ai_due(uint16_t deadline)
{
    return (int16_t)(uint16_t)(deadline - g_ai_now()) <= 0;
}

static uint16_t g_ai_deadline(e_fx seconds)
{
    return (uint16_t)(g_ai_now() + G_AI_TICKS(seconds));
}

/* Squared horizontal distance, in m^2 (e_fx). */
static e_fx g_ai_dist2(e_fx ax, e_fx az, e_fx bx, e_fx bz)
{
    int64_t dx = (int64_t)ax - bx, dz = (int64_t)az - bz;
    int64_t d2 = (dx * dx + dz * dz) >> E_FX_SHIFT;
    return d2 > E_FX_MAX ? E_FX_MAX : (e_fx)d2;
}

static int g_ai_within(e_fx ax, e_fx az, e_fx bx, e_fx bz, e_fx r)
{
    return g_ai_dist2(ax, az, bx, bz) < e_fxmul(r, r);
}

/* The yaw that faces from (0, 0) along (dx, dz): forward is (-sin, -cos). */
static e_angle g_ai_yaw_of(e_fx dx, e_fx dz)
{
    return e_atan2(-dx, -dz);
}

static int g_ai_cell(e_fx v)
{
    return (int)(v >> E_CELL_SHIFT);
}

static e_fx g_ai_centre(int c)
{
    return (e_fx)((uint32_t)c << E_CELL_SHIFT) + G_AI_HALF_CELL;
}

/* Highest surface at the centre of cell (cx, cz): the cell top, or an
 * object's blocking volume over it (a building). */
static e_fx g_ai_top(const e_world *w, int cx, int cz)
{
    return e_world_height_at(w, g_ai_centre(cx), g_ai_centre(cz));
}

static int g_ai_sidewalk(const e_world *w, int cx, int cz)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    return c->ground == DATA_GROUND_SIDEWALK &&
           !(c->flags & (E_CELL_SOLID | E_CELL_WATER)) &&
           g_ai_top(w, cx, cz) <= e_cell_top(c) + E_STEP_MAX;
}

/* A cell a character cannot walk into from floor height y. */
static int g_ai_blocked(const e_world *w, int cx, int cz, e_fx y)
{
    const e_cell *c = e_world_cell_at(w, cx, cz);
    return (c->flags & (E_CELL_SOLID | E_CELL_WATER)) || g_ai_top(w, cx, cz) > y + E_STEP_MAX;
}

/* 1 when cell (cx, cz) is in the active chunks. */
static int g_ai_cell_active(const e_world *w, int cx, int cz)
{
    int kx = cx >> 4, kz = cz >> 4;   /* E_CHUNK_CELLS = 16 */
    return cx >= 0 && cz >= 0 && cx < w->cells_w && cz < w->cells_h &&
           kx >= w->active_x0 && kx < w->active_x1 && kz >= w->active_z0 &&
           kz < w->active_z1;
}

/* The player on foot (a flee threat), or NULL. */
static const g_character *g_ai_player_on_foot(void)
{
    const g_character *p = g_player();
    if (!g_character_alive(p) || (p->flags & G_CHAR_IN_VEHICLE)) {
        return NULL;
    }
    return p;
}

/* 1 for a living AI pedestrian on foot. */
static int g_ai_is_walker(const g_character *ch)
{
    return (ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE | G_CHAR_DEAD)) == G_CHAR_ACTIVE &&
           ch->ctrl == G_CTRL_PEDESTRIAN;
}

/* 1 for the corpse of an AI pedestrian, on foot, that the spawner may
 * remove. */
static int g_ai_owned_corpse(const g_character *ch)
{
    return (ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE | G_CHAR_DEAD)) ==
               (G_CHAR_ACTIVE | G_CHAR_DEAD) &&
           ch->ctrl == G_CTRL_PEDESTRIAN && g_character_can_despawn(ch);
}

/* The AI driver of an active car, or NULL. */
static g_character *g_ai_ai_driver(const g_vehicle *v)
{
    g_character *d;
    if (!(v->flags & G_VEH_ACTIVE)) {
        return NULL;
    }
    d = g_character_get(v->driver);
    if (!g_character_alive(d) || d->ctrl != G_CTRL_PEDESTRIAN ||
        !(d->flags & G_CHAR_IN_VEHICLE)) {
        return NULL;
    }
    return d;
}

static void g_ai_clear_intent(g_intent *it)
{
    memset(it, 0, sizeof(*it));
}

/* ------------------------------------------------------------------------- */
/* Pedestrian brain                                                          */
/* ------------------------------------------------------------------------- */

/* Writes the intent that walks ch towards (tx, tz): turn towards it, walk
 * at `move` (slower when close), not at all while facing away. */
static void g_ai_walk_to(g_character *ch, e_fx tx, e_fx tz, e_fx move, int run)
{
    e_fx dx = tx - ch->body.x, dz = tz - ch->body.z;
    e_fx dist = e_vec2_length(e_v2(dx, dz));
    int32_t err;
    g_intent *it = &ch->intent;

    g_ai_clear_intent(it);
    ch->brain.target_x = tx;
    ch->brain.target_z = tz;
    if (dist < E_FX_FRAC(3, 20)) {
        return;
    }
    err = (int16_t)(e_angle)(g_ai_yaw_of(dx, dz) - ch->heading);
    /* Full turn at 60 degrees of error: about the turn of one think. */
    it->turn = g_clamp((e_fx)(((int64_t)err * E_FX_ONE) / E_ANGLE_DEG(60)), -E_FX_ONE,
                       E_FX_ONE);
    if (err > E_ANGLE_DEG(40) || err < -E_ANGLE_DEG(40)) {
        return;     /* turn on the spot first */
    }
    it->move = e_fxmin(move, e_fxmul(dist, E_FX_FRAC(4, 5)) + E_FX_FRAC(1, 10));
    if (run) {
        it->buttons = G_INTENT_RUN;
    }
}

/* The nearest car or player that frightens ch, in *tx, *tz. */
static int g_ai_threat(const g_character *ch, e_fx *tx, e_fx *tz)
{
    const g_character *p = g_ai_player_on_foot();
    e_fx best = E_FX_MAX;
    int i, found = 0;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        const g_vehicle *v = g_vehicle_get(i);
        e_fx r, d2;
        if (!(v->flags & G_VEH_ACTIVE)) {
            continue;
        }
        r = e_fxabs(v->speed) > E_FX_ONE ? G_AI_FLEE_FAST_DIST : G_AI_FLEE_CAR_DIST;
        d2 = g_ai_dist2(ch->body.x, ch->body.z, v->body.x, v->body.z);
        if (d2 < e_fxmul(r, r) && d2 < best) {
            best = d2;
            *tx = v->body.x;
            *tz = v->body.z;
            found = 1;
        }
    }
    if (p != NULL && p != ch) {
        e_fx d2 = g_ai_dist2(ch->body.x, ch->body.z, p->body.x, p->body.z);
        if (d2 < e_fxmul(G_AI_FLEE_PLAYER_DIST, G_AI_FLEE_PLAYER_DIST) && d2 < best) {
            *tx = p->body.x;
            *tz = p->body.z;
            found = 1;
        }
    }
    return found;
}

/* The centre of the farthest sidewalk cell up to `ahead` cells from (cx, cz)
 * along dir (at least one, which must be sidewalk). */
static void g_ai_ahead(const e_world *w, int cx, int cz, int dir, int ahead, e_fx *tx,
                       e_fx *tz)
{
    int n = 1;
    while (n < ahead && g_ai_sidewalk(w, cx + g_ai_dir_x[dir] * (n + 1),
                                      cz + g_ai_dir_z[dir] * (n + 1))) {
        n++;
    }
    *tx = g_ai_centre(cx + g_ai_dir_x[dir] * n);
    *tz = g_ai_centre(cz + g_ai_dir_z[dir] * n);
}

/* Sidewalk cells in a row from (cx, cz) along dir, not counting (cx, cz),
 * up to max. */
static int g_ai_run_len(const e_world *w, int cx, int cz, int dir, int max)
{
    int n = 0;
    while (n < max && g_ai_sidewalk(w, cx + g_ai_dir_x[dir] * (n + 1),
                                    cz + g_ai_dir_z[dir] * (n + 1))) {
        n++;
    }
    return n;
}

/* A random sidewalk direction from (cx, cz) among `mask` (bit per
 * direction) whose sidewalk runs at least `min_run` cells, or -1. */
static int g_ai_pick_dir_run(const e_world *w, int cx, int cz, unsigned mask, int min_run)
{
    int options[4], n = 0, d;
    for (d = 0; d < 4; d++) {
        if ((mask & (1u << d)) && g_ai_run_len(w, cx, cz, d, min_run) >= min_run) {
            options[n++] = d;
        }
    }
    return n > 0 ? options[g_ai_rand_below((uint32_t)n)] : -1;
}

/* A random sidewalk direction among `mask`, preferring the ones that lead
 * somewhere (G_AI_BRANCH_RUN cells) over the width of the sidewalk. */
static int g_ai_pick_dir(const e_world *w, int cx, int cz, unsigned mask)
{
    int d = g_ai_pick_dir_run(w, cx, cz, mask, G_AI_BRANCH_RUN);
    return d >= 0 ? d : g_ai_pick_dir_run(w, cx, cz, mask, 1);
}

static void g_ai_set_dir(g_brain *br, int dir)
{
    br->arg = (uint8_t)((br->arg & ~3u) | ((unsigned)dir & 3u));
}

/* Flee mode until at least `seconds` from now (a later deadline already
 * set is kept). */
static void g_ai_flee_until(g_brain *br, e_fx seconds)
{
    uint16_t deadline = g_ai_deadline(seconds);
    if (br->mode != G_AI_PED_FLEE || (int16_t)(uint16_t)(deadline - br->timer) > 0) {
        br->timer = deadline;
    }
    br->mode = G_AI_PED_FLEE;
}

static void g_ai_wait(g_character *ch, e_fx seconds)
{
    g_ai_clear_intent(&ch->intent);
    ch->brain.mode = G_AI_PED_WAIT;
    ch->brain.timer = g_ai_deadline(seconds);
}

/* Off the sidewalk: walk to the nearest sidewalk cell centre (rings of
 * growing radius around the cell), or wait. */
static void g_ai_return(const e_world *w, g_character *ch, int cx, int cz, int run)
{
    int r, i;
    ch->brain.mode = G_AI_PED_RETURN;
    for (r = 1; r <= G_AI_PED_SEARCH; r++) {
        for (i = -r; i <= r; i++) {
            /* The four sides of the ring. */
            const int xs[4] = { cx + i, cx + i, cx - r, cx + r };
            const int zs[4] = { cz - r, cz + r, cz + i, cz + i };
            int k;
            for (k = 0; k < 4; k++) {
                if (g_ai_sidewalk(w, xs[k], zs[k])) {
                    g_ai_walk_to(ch, g_ai_centre(xs[k]), g_ai_centre(zs[k]), G_AI_PED_WALK_MOVE,
                                 run);
                    return;
                }
            }
        }
    }
    g_ai_wait(ch, E_FX(2));
}

/* On a sidewalk cell: the next leg of the walk (or of the flight, with
 * flee = 1 and the threat at (hx, hz)). */
static void g_ai_plan_leg(const e_world *w, g_character *ch, int cx, int cz, int flee, e_fx hx,
                          e_fx hz)
{
    g_brain *br = &ch->brain;
    int dir = br->arg & 3;
    e_fx ccx = g_ai_centre(cx), ccz = g_ai_centre(cz);
    int centred = g_ai_within(ch->body.x, ch->body.z, ccx, ccz, E_FX_FRAC(2, 5));
    int fwd_ok = g_ai_sidewalk(w, cx + g_ai_dir_x[dir], cz + g_ai_dir_z[dir]);
    int want = dir;
    e_fx tx, tz;

    if (flee) {
        /* The sidewalk direction that leads farthest from the threat; keep
         * the current one while it does not lead towards it. */
        e_fx ax = ch->body.x - hx, az = ch->body.z - hz;
        e_fx best = E_FX_MIN;
        int d;
        want = -1;
        for (d = 0; d < 4; d++) {
            e_fx score;
            if (!g_ai_sidewalk(w, cx + g_ai_dir_x[d], cz + g_ai_dir_z[d])) {
                continue;
            }
            score = g_ai_dir_x[d] * ax + g_ai_dir_z[d] * az;
            if (d == dir && score >= 0) {
                score = E_FX_MAX;
            }
            if (score > best) {
                best = score;
                want = d;
            }
        }
        if (want < 0) {
            /* No sidewalk around: just run away. */
            e_vec2 away = e_vec2_normalize(e_v2(ax, az));
            g_ai_walk_to(ch, ch->body.x + 4 * away.x, ch->body.z + 4 * away.y, E_FX_ONE, 1);
            return;
        }
    } else if (!fwd_ok) {
        /* Corner or end of the sidewalk: to the centre first, then turn. */
        if (centred) {
            want = g_ai_pick_dir(w, cx, cz, 0xFu & ~(1u << dir) & ~(1u << ((dir + 2) & 3)));
            if (want < 0) {
                want = g_ai_pick_dir(w, cx, cz, 1u << ((dir + 2) & 3));
            }
            if (want < 0) {
                g_ai_wait(ch, E_FX(2));
                return;
            }
        }
    } else if (centred && g_ai_rand_below(G_AI_PED_TURN_ODDS) == 0) {
        /* Now and then, take a side branch. */
        int side = g_ai_pick_dir_run(w, cx, cz, 0xFu & ~(1u << dir) & ~(1u << ((dir + 2) & 3)),
                                     G_AI_BRANCH_RUN);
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
        g_ai_set_dir(br, want);
        g_ai_ahead(w, cx, cz, want, flee ? G_AI_PED_AHEAD + 1 : G_AI_PED_AHEAD, &tx, &tz);
    }
    g_ai_walk_to(ch, tx, tz, flee ? E_FX_ONE : G_AI_PED_WALK_MOVE, flee);
}

void g_ai_think(e_engine *e, g_character *ch)
{
    const e_world *w = e_engine_world(e);
    g_brain *br = &ch->brain;
    int cx = g_ai_cell(ch->body.x), cz = g_ai_cell(ch->body.z);
    int on_sidewalk = g_ai_sidewalk(w, cx, cz);
    /* Without a threat in sight, a fleeing pedestrian runs on, away from a
     * point behind it along the direction it chose (T16: not its heading,
     * which still faces the danger while it turns round after an alert). */
    int dir = br->arg & 3;
    e_fx hx = ch->body.x - g_ai_dir_x[dir] * E_FX(4);
    e_fx hz = ch->body.z - g_ai_dir_z[dir] * E_FX(4);

    if (br->arg & G_AI_ALERTED) {
        /* g_ai_alert stored the danger point in the target. */
        hx = br->target_x;
        hz = br->target_z;
    }
    br->arg = (uint8_t)(br->arg & ~(G_AI_URGENT | G_AI_ALERTED));

    if (g_ai_threat(ch, &hx, &hz)) {
        g_ai_flee_until(br, G_AI_FLEE_TIME);
    }

    switch (br->mode) {
    case G_AI_PED_FLEE:
        if (!g_ai_due(br->timer)) {
            if (!on_sidewalk) {
                g_ai_return(w, ch, cx, cz, 1);
                br->mode = G_AI_PED_FLEE;   /* still running */
            } else {
                g_ai_plan_leg(w, ch, cx, cz, 1, hx, hz);
            }
            return;
        }
        br->mode = G_AI_PED_WALK;
        break;
    case G_AI_PED_WAIT:
        if (!g_ai_due(br->timer)) {
            g_ai_clear_intent(&ch->intent);
            return;
        }
        br->mode = G_AI_PED_WALK;
        break;
    case G_AI_PED_NEW: {
        /* Start along the sidewalk, in a random direction. */
        int d = g_ai_pick_dir(w, cx, cz, 0xFu);
        g_ai_set_dir(br, d >= 0 ? d : (int)g_ai_rand_below(4));
        br->mode = G_AI_PED_WALK;
        break;
    }
    default:
        break;
    }

    if (!on_sidewalk) {
        g_ai_return(w, ch, cx, cz, 0);
        return;
    }
    if (br->mode == G_AI_PED_RETURN) {
        int d = g_ai_pick_dir(w, cx, cz, 0xFu);
        if (d >= 0) {
            g_ai_set_dir(br, d);
        }
        br->mode = G_AI_PED_WALK;
    }
    if (g_ai_rand_below(G_AI_PED_PAUSE_ODDS) == 0) {
        g_ai_wait(ch, E_FX(1) + (e_fx)g_ai_rand_below((uint32_t)E_FX(2)));
        return;
    }
    g_ai_plan_leg(w, ch, cx, cz, 0, 0, 0);
}

/* The reflex of every frame: a pedestrian about to step off the sidewalk
 * (or into a wall when it is off the sidewalk) stops and thinks at once. */
static void g_ai_reflex(const e_world *w, g_character *ch)
{
    e_vec3 f;
    e_fx reach;
    int cx, cz, px, pz, ok;
    if (ch->brain.mode == G_AI_PED_NEW) {
        ch->brain.arg |= G_AI_URGENT;
        return;
    }
    if (ch->intent.move <= 0) {
        return;
    }
    f = e_yaw_forward(ch->heading);
    reach = E_FX_FRAC(9, 20) + e_fxmul(e_fxabs(ch->speed), E_FX_FRAC(3, 20));
    cx = g_ai_cell(ch->body.x);
    cz = g_ai_cell(ch->body.z);
    px = g_ai_cell(ch->body.x + e_fxmul(f.x, reach));
    pz = g_ai_cell(ch->body.z + e_fxmul(f.z, reach));
    if (px == cx && pz == cz) {
        return;
    }
    if (g_ai_sidewalk(w, cx, cz)) {
        ok = g_ai_sidewalk(w, px, pz);
    } else {
        ok = !g_ai_blocked(w, px, pz, ch->body.y);
    }
    if (!ok) {
        ch->intent.move = 0;
        ch->brain.arg |= G_AI_URGENT;
    }
}

/* ------------------------------------------------------------------------- */
/* Driver brain                                                              */
/* ------------------------------------------------------------------------- */

/*
 * The path of a driver, three straight segments: k[0] -> k[1] -> k[2] ->
 * k[3]. For a left or right turn, k[1] = k[2] is the elbow where the lines
 * of lane a and lane b cross, so that the pursuit of a point ahead draws a
 * round turn inside the junction; otherwise (straight on, U-turn) k[1] is the
 * end of a, k[2] the start of b, and the middle segment is the connector of
 * e_roads.h. k[0] is the start of a, k[3] the end of b.
 */
typedef struct g_ai_path {
    e_road_lane_info a, b;
    e_fx   kx[4], kz[4];
    e_vec2 dir[3];      /* unit directions of the segments */
    e_fx   len[3];      /* their lengths (len[1] = 0 at an elbow) */
} g_ai_path;

static void g_ai_path_make(const e_game_data *d, int a, int b, g_ai_path *p)
{
    e_fx cx, cz, cross;
    e_road_lane_info_get(d, a, &p->a);
    e_road_lane_info_get(d, b, &p->b);
    p->kx[0] = p->a.x0;
    p->kz[0] = p->a.z0;
    p->kx[3] = p->b.x1;
    p->kz[3] = p->b.z1;
    p->dir[0] = e_v2(p->a.dx, p->a.dz);
    p->dir[2] = e_v2(p->b.dx, p->b.dz);
    cx = p->b.x0 - p->a.x1;
    cz = p->b.z0 - p->a.z1;
    cross = e_fxmul(p->a.dx, p->b.dz) - e_fxmul(p->a.dz, p->b.dx);
    if (e_fxabs(cross) > E_FX_FRAC(7, 10)) {
        /* Elbow: a.p1 + t a.d on the line of b. */
        e_fx t = e_fxdiv(e_fxmul(cx, p->b.dz) - e_fxmul(cz, p->b.dx), cross);
        e_fx u;
        t = e_fxclamp(t, 0, E_FX(24));
        p->kx[1] = p->kx[2] = p->a.x1 + e_fxmul(t, p->a.dx);
        p->kz[1] = p->kz[2] = p->a.z1 + e_fxmul(t, p->a.dz);
        u = e_fxmul(p->b.x0 - p->kx[2], p->b.dx) + e_fxmul(p->b.z0 - p->kz[2], p->b.dz);
        p->len[0] = p->a.length + t;
        p->len[1] = 0;
        p->dir[1] = p->dir[2];
        p->len[2] = p->b.length + e_fxmax(u, 0);
    } else {
        p->kx[1] = p->a.x1;
        p->kz[1] = p->a.z1;
        p->kx[2] = p->b.x0;
        p->kz[2] = p->b.z0;
        p->len[0] = p->a.length;
        p->len[1] = e_vec2_length(e_v2(cx, cz));
        p->dir[1] = p->len[1] > 0 ? e_vec2_normalize(e_v2(cx, cz)) : p->dir[0];
        p->len[2] = p->b.length;
    }
}

/* The point at distance s along the path (s = 0 at k[0]). */
static void g_ai_path_point(const g_ai_path *p, e_fx s, e_fx *x, e_fx *z)
{
    int i;
    s = e_fxmax(s, 0);
    for (i = 0; i < 2 && s > p->len[i]; i++) {
        s -= p->len[i];
    }
    s = e_fxmin(s, p->len[i]);
    *x = p->kx[i] + e_fxmul(s, p->dir[i].x);
    *z = p->kz[i] + e_fxmul(s, p->dir[i].y);
}

/* The segment of the path nearest to (x, z) (1 or 2; the first one counts
 * as 1 past its end), and in *s the path distance of the projection. */
static int g_ai_path_locate(const g_ai_path *p, e_fx x, e_fx z, e_fx *s)
{
    e_fx best = E_FX_MAX, base = 0;
    int i, seg = 0;
    *s = 0;     /* every distance saturated (out of range): the path start */
    for (i = 0; i < 3; i++) {
        e_fx t = e_fxmul(x - p->kx[i], p->dir[i].x) + e_fxmul(z - p->kz[i], p->dir[i].y);
        e_fx d2;
        t = e_fxclamp(t, 0, p->len[i]);
        d2 = g_ai_dist2(x, z, p->kx[i] + e_fxmul(t, p->dir[i].x),
                        p->kz[i] + e_fxmul(t, p->dir[i].y));
        if (d2 < best || (i == 2 && d2 == best)) {
            best = d2;
            seg = i;
            *s = base + t;
        }
        base += p->len[i];
    }
    return seg;
}

/* Distance along a lane of (x, z): projection on its line. */
static e_fx g_ai_lane_along(const e_road_lane_info *l, e_fx x, e_fx z)
{
    return e_fxmul(x - l->x0, l->dx) + e_fxmul(z - l->z0, l->dz);
}

/* The speed limit an obstacle ahead of the car sets (a car or a character
 * on foot in a corridor along the car's heading), or `limit`. */
static e_fx g_ai_obstacles(const g_vehicle *v, e_fx limit)
{
    e_vec3 f = e_yaw_forward(v->heading);
    int i;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        const g_vehicle *o = g_vehicle_get(i);
        e_fx rx, rz, ahead, side;
        if (o == v || !(o->flags & G_VEH_ACTIVE)) {
            continue;
        }
        rx = o->body.x - v->body.x;
        rz = o->body.z - v->body.z;
        ahead = e_fxmul(rx, f.x) + e_fxmul(rz, f.z);
        side = e_fxabs(e_fxmul(rx, f.z) - e_fxmul(rz, f.x));
        if (ahead > 0 && ahead < E_FX(22) && side < 2 * G_VEH_HALF_W + E_FX_FRAC(1, 5)) {
            e_fx gap = ahead - 2 * G_VEH_HALF_L - G_AI_CAR_GAP;
            limit = e_fxmin(limit, e_fxmax(e_fxmul(gap, E_FX_FRAC(4, 5)), 0));
        }
    }
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const g_character *c = g_character_get(i);
        e_fx rx, rz, ahead, side;
        if ((c->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE)) != G_CHAR_ACTIVE) {
            continue;
        }
        rx = c->body.x - v->body.x;
        rz = c->body.z - v->body.z;
        ahead = e_fxmul(rx, f.x) + e_fxmul(rz, f.z);
        side = e_fxabs(e_fxmul(rx, f.z) - e_fxmul(rz, f.x));
        if (ahead > 0 && ahead < E_FX(16) && side < G_VEH_HALF_W + E_FX_FRAC(3, 5)) {
            e_fx gap = ahead - G_VEH_HALF_L - G_CHAR_HALF_W - G_AI_CAR_PED_GAP;
            limit = e_fxmin(limit, e_fxmax(e_fxmul(gap, E_FX_FRAC(4, 5)), 0));
        }
    }
    return limit;
}

/* The brake of a stop, proportional to the speed: held until the next
 * think (a few tenths of a second) it never pushes the car into reverse. */
static e_fx g_ai_stop_move(const g_vehicle *v)
{
    /* Braking at 12 m/s^2 * |move| for ~0.25 s takes 0.6 * speed off. */
    return v->speed > E_FX_FRAC(1, 5) ? -e_fxmin(e_fxmul(v->speed, E_FX_FRAC(1, 5)), E_FX_ONE)
                                      : 0;
}

/* The move that keeps the car at `want` m/s: move > 0 asks g_vehicle_step
 * for a fraction of G_VEH_MAX_SPEED (it accelerates up to it, or coasts
 * down to it); a car well above `want` brakes. */
static e_fx g_ai_speed_move(const g_vehicle *v, e_fx want)
{
    e_fx over = v->speed - want;
    if (over > E_FX(1)) {
        return -e_fxmin(e_fxmul(over, E_FX_FRAC(1, 5)), E_FX_ONE);
    }
    return g_clamp(e_fxdiv(want, G_VEH_MAX_SPEED), 0, E_FX_ONE);
}

/* Brake to a stop (never into reverse). */
static void g_ai_brake(const g_vehicle *v, g_intent *it)
{
    g_ai_clear_intent(it);
    it->move = g_ai_stop_move(v);
}

/* 1 when the point `dist` metres ahead of the car centre (behind when
 * negative) is on a road cell. */
static int g_ai_road_at(const e_world *w, const g_vehicle *v, e_fx dist)
{
    e_vec3 f = e_yaw_forward(v->heading);
    const e_cell *c = e_world_cell_at_pos(w, v->body.x + e_fxmul(f.x, dist),
                                          v->body.z + e_fxmul(f.z, dist));
    return c->ground == DATA_GROUND_ROAD && !(c->flags & E_CELL_SOLID);
}

/* The three-point turn of a dead end. Returns 1 while it goes on. */
static int g_ai_uturn(const e_world *w, g_vehicle *v, g_intent *it, e_angle from)
{
    g_drive_brain *br = &v->brain;
    int32_t turned = (int16_t)(e_angle)(v->heading - from);
    const e_fx reach = G_VEH_HALF_L + E_FX(1);
    g_ai_clear_intent(it);
    if (turned < 0) {
        turned += 65536;   /* the turn is to the left, CCW */
    }
    if (turned >= E_ANGLE_DEG(150) && turned < E_ANGLE_DEG(300)) {
        return 0;
    }
    if (br->timer == 0) {
        if (turned >= E_ANGLE_DEG(85) || !g_ai_road_at(w, v, reach)) {
            br->timer = 1;
        } else {
            it->turn = E_FX_ONE;
            it->move = g_ai_speed_move(v, G_AI_CAR_UTURN_SPEED);
            return 1;
        }
    }
    if (!g_ai_road_at(w, v, -reach)) {
        br->timer = 0;      /* the back is at the edge: forward again */
        it->turn = E_FX_ONE;
        it->move = g_ai_speed_move(v, G_AI_CAR_UTURN_SPEED);
        return 1;
    }
    it->turn = -E_FX_ONE;
    /* Brake, then reverse at |move| * G_VEH_MAX_REVERSE. */
    it->move = v->speed > E_FX_FRAC(1, 5) ? -E_FX_ONE
                                          : -e_fxdiv(G_AI_CAR_UTURN_SPEED, G_VEH_MAX_REVERSE);
    return 1;
}

void g_ai_drive(e_engine *e, g_vehicle *v, g_character *driver)
{
    const e_game_data *d = e_engine_world(e)->data;
    g_drive_brain *br = &v->brain;
    g_intent *it = &driver->intent;
    g_ai_path path;
    e_fx s, look, tx, tz, want, limit;
    int32_t err;
    e_road_turn_kind turn;

    /* The character's own brain restarts when it gets out. */
    memset(&driver->brain, 0, sizeof(driver->brain));

    if (br->mode == G_AI_DRV_NEW || br->mode == G_AI_DRV_LOST || br->lane == G_LANE_NONE ||
        (int)br->lane >= e_road_lane_count(d)) {
        e_fx along = 0;
        int lane = e_road_nearest_lane(d, v->body.x, v->body.z, v->heading,
                                       G_AI_CAR_LANE_SEARCH, &along);
        if (lane == E_ROAD_NONE) {
            br->mode = G_AI_DRV_LOST;
            br->lane = G_LANE_NONE;
            g_ai_brake(v, it);
            return;
        }
        br->lane = (uint16_t)lane;
        br->next_lane = G_LANE_NONE;
        br->along = along;
        br->mode = G_AI_DRV_LANE;
        br->arg = 0;
    }
    if (br->next_lane == G_LANE_NONE) {
        br->next_lane = (uint16_t)e_road_next_lane(d, br->lane, g_ai_rand());
    }
    g_ai_path_make(d, br->lane, br->next_lane, &path);

    /* Where the car is on its path; the lane switch past the node. */
    if (br->mode == G_AI_DRV_LANE) {
        br->along = g_ai_lane_along(&path.a, v->body.x, v->body.z);
        if (br->along >= path.a.length) {
            br->mode = G_AI_DRV_NODE;
        }
    }
    if (br->mode == G_AI_DRV_NODE &&
        e_road_turn(d, br->lane, br->next_lane) == E_ROAD_UTURN) {
        br->mode = G_AI_DRV_UTURN;
        br->timer = 0;
    }
    if (br->mode == G_AI_DRV_UTURN) {
        if (g_ai_uturn(e_engine_world(e), v, it, path.a.heading)) {
            return;
        }
        br->lane = br->next_lane;
        br->next_lane = (uint16_t)e_road_next_lane(d, br->lane, g_ai_rand());
        g_ai_path_make(d, br->lane, br->next_lane, &path);
        br->mode = G_AI_DRV_LANE;
        br->along = g_ai_lane_along(&path.a, v->body.x, v->body.z);
        br->timer = 0;
    }
    if (br->mode == G_AI_DRV_NODE) {
        /* Across the node: lane b once the car is nearest to its segment. */
        if (g_ai_path_locate(&path, v->body.x, v->body.z, &s) == 2) {
            br->lane = br->next_lane;
            br->next_lane = (uint16_t)e_road_next_lane(d, br->lane, g_ai_rand());
            g_ai_path_make(d, br->lane, br->next_lane, &path);
            br->mode = G_AI_DRV_LANE;
            br->along = g_ai_lane_along(&path.a, v->body.x, v->body.z);
            s = br->along;
        } else {
            br->along = s;
        }
    } else {
        s = br->along;
    }
    /* Too far from the lane (pushed, or the player drove it away): find the
     * nearest lane again at the next think. */
    if (br->mode == G_AI_DRV_LANE &&
        e_fxabs(e_fxmul(v->body.x - path.a.x0, path.a.dz) -
                e_fxmul(v->body.z - path.a.z0, path.a.dx)) > E_FX(6)) {
        br->mode = G_AI_DRV_LOST;
    }

    /* Steering towards the look-ahead point. */
    look = G_AI_CAR_LOOK + e_fxmul(e_fxmax(v->speed, 0), E_FX_HALF);
    g_ai_path_point(&path, s + look, &tx, &tz);
    err = (int16_t)(e_angle)(g_ai_yaw_of(tx - v->body.x, tz - v->body.z) - v->heading);

    /* Speed: cruise, slower for a turn ahead and across the node, and for
     * what is in front. */
    want = G_AI_CAR_CRUISE;
    turn = e_road_turn(d, br->lane, br->next_lane);
    if (turn != E_ROAD_STRAIGHT) {
        e_fx slow = turn == E_ROAD_UTURN ? G_AI_CAR_UTURN_SPEED : G_AI_CAR_TURN_SPEED;
        e_fx left = br->mode == G_AI_DRV_NODE ? 0 : e_fxmax(path.a.length - s, 0);
        want = e_fxmin(want, slow + e_fxmul(left, E_FX_FRAC(3, 5)));
    }
    if (err > E_ANGLE_DEG(30) || err < -E_ANGLE_DEG(30)) {
        want = e_fxmin(want, G_AI_CAR_TURN_SPEED);
    }
    limit = g_ai_obstacles(v, want);

    g_ai_clear_intent(it);
    it->turn = g_clamp((e_fx)(((int64_t)err * E_FX_ONE) / E_ANGLE_DEG(30)), -E_FX_ONE,
                       E_FX_ONE);
    if (limit < E_FX(1)) {
        it->move = g_ai_stop_move(v);
    } else {
        it->move = g_ai_speed_move(v, limit);
    }

    /* Stuck: wants to go, does not move. */
    if (limit > E_FX(2) && v->speed < E_FX_HALF) {
        if (++br->arg >= G_AI_STUCK_THINKS) {
            br->arg = 0;
            br->mode = G_AI_DRV_LOST;
        }
    } else {
        br->arg = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Spawner                                                                   */
/* ------------------------------------------------------------------------- */

typedef struct g_ai_census {
    int free_chars;     /* inactive character slots */
    int free_cars;      /* inactive car slots */
    int non_ai;         /* active characters the spawner does not own */
    int walkers;        /* AI pedestrians on foot that may be despawned */
    int cars;           /* AI cars (not persistent, no driver or an AI one) */
} g_ai_census;

/* 1 for a car the spawner owns (and may despawn). */
static int g_ai_owned_car(const g_vehicle *v)
{
    const g_character *d;
    if ((v->flags & (G_VEH_ACTIVE | G_VEH_PERSISTENT | G_VEH_LAST_DRIVEN)) != G_VEH_ACTIVE) {
        return 0;
    }
    d = g_character_get(v->driver);
    return d == NULL || (g_character_can_despawn(d) && d->ctrl == G_CTRL_PEDESTRIAN);
}

/* 1 for a pedestrian the spawner owns. */
static int g_ai_owned_walker(const g_character *ch)
{
    return g_ai_is_walker(ch) && g_character_can_despawn(ch);
}

static void g_ai_count(g_ai_census *c)
{
    int i;
    memset(c, 0, sizeof(*c));
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const g_character *ch = g_character_get(i);
        if (!(ch->flags & G_CHAR_ACTIVE)) {
            c->free_chars++;
        } else if (g_ai_owned_walker(ch)) {
            c->walkers++;
        } else if (!(ch->ctrl == G_CTRL_PEDESTRIAN && (ch->flags & G_CHAR_IN_VEHICLE) &&
                     g_character_can_despawn(ch))) {
            c->non_ai++;
        }
    }
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        const g_vehicle *v = g_vehicle_get(i);
        if (!(v->flags & G_VEH_ACTIVE)) {
            c->free_cars++;
        } else if (g_ai_owned_car(v)) {
            c->cars++;
        }
    }
}

void g_ai_clear(e_engine *e)
{
    int i;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        if (g_ai_owned_car(g_vehicle_get(i))) g_vehicle_remove(e, i);
    }
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const g_character *ch = g_character_get(i);
        if (g_ai_owned_walker(ch) || g_ai_owned_corpse(ch)) g_character_remove(i);
    }
    memset(g_ai_s.hidden, 0, sizeof(g_ai_s.hidden));
}

/* 1 when a thing at (x, z) is hidden: out of the view and not near. */
static int g_ai_hidden(const e_view *view, e_fx x, e_fx y, e_fx z, e_fx radius)
{
    if (g_ai_within(x, z, view->pos.x, view->pos.z, G_AI_SPAWN_MIN_DIST)) {
        return 0;
    }
    return !e_view_sphere_visible(view, e_v3(x, y + E_FX(1), z), radius);
}

/* 1 when (x, z) is a valid spawn place: in the ring around the camera, in
 * the active chunks, out of view. */
static int g_ai_spawn_place(const e_world *w, const e_view *view, e_fx x, e_fx z, e_fx radius)
{
    e_fx d2 = g_ai_dist2(x, z, view->pos.x, view->pos.z);
    if (d2 < e_fxmul(G_AI_SPAWN_MIN_DIST, G_AI_SPAWN_MIN_DIST) ||
        d2 > e_fxmul(G_AI_SPAWN_MAX_DIST, G_AI_SPAWN_MAX_DIST) ||
        !g_ai_cell_active(w, g_ai_cell(x), g_ai_cell(z))) {
        return 0;
    }
    return !e_view_sphere_visible(view, e_v3(x, e_world_height_at(w, x, z) + E_FX(1), z),
                                  radius);
}

/* 1 when no character (on foot) and no car is within r of (x, z). */
static int g_ai_place_free(e_fx x, e_fx z, e_fx r_char, e_fx r_car)
{
    int i;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const g_character *ch = g_character_get(i);
        if ((ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE)) == G_CHAR_ACTIVE &&
            g_ai_within(x, z, ch->body.x, ch->body.z, r_char)) {
            return 0;
        }
    }
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        const g_vehicle *v = g_vehicle_get(i);
        if ((v->flags & G_VEH_ACTIVE) && g_ai_within(x, z, v->body.x, v->body.z, r_car)) {
            return 0;
        }
    }
    return 1;
}

static void g_ai_spawn_walker(e_engine *e, const e_view *view)
{
    const e_world *w = e_engine_world(e);
    int t;
    for (t = 0; t < G_AI_SPAWN_TRIES; t++) {
        e_angle a = (e_angle)g_ai_rand();
        e_fx r = G_AI_SPAWN_MIN_DIST +
                 (e_fx)g_ai_rand_below((uint32_t)(G_AI_SPAWN_MAX_DIST - G_AI_SPAWN_MIN_DIST));
        e_vec3 f = e_yaw_forward(a);
        int cx = g_ai_cell(view->pos.x + e_fxmul(f.x, r));
        int cz = g_ai_cell(view->pos.z + e_fxmul(f.z, r));
        e_fx x = g_ai_centre(cx), z = g_ai_centre(cz);
        int i;
        if (!g_ai_sidewalk(w, cx, cz) || !g_ai_spawn_place(w, view, x, z, E_FX(2)) ||
            !g_ai_place_free(x, z, E_FX(2), E_FX(4))) {
            continue;
        }
        i = g_character_spawn(e, x, z, (e_angle)(g_ai_rand_below(4) * E_ANGLE_QUARTER),
                              G_CTRL_PEDESTRIAN, 0);
        if (i >= 0) {
            g_character *ch = g_character_get(i);
            ch->prefab = G_AI_PED_PREFAB;
            ch->brain.arg = G_AI_URGENT;
        }
        return;
    }
}

static void g_ai_spawn_car(e_engine *e, const e_view *view)
{
    const e_world *w = e_engine_world(e);
    const e_game_data *d = w->data;
    int lanes = e_road_lane_count(d), t;
    if (lanes <= 0) {
        return;
    }
    for (t = 0; t < G_AI_SPAWN_TRIES; t++) {
        int lane = (int)g_ai_rand_below((uint32_t)lanes);
        e_fx len = e_road_lane_length(d, lane), along, x, z;
        e_angle heading;
        int vi, ci;
        g_vehicle *v;
        if (len < E_FX(8)) {
            continue;
        }
        along = E_FX(3) + (e_fx)g_ai_rand_below((uint32_t)(len - E_FX(6)));
        e_road_lane_point(d, lane, along, &x, &z, &heading);
        if (!g_ai_spawn_place(w, view, x, z, E_FX(3)) || !g_ai_place_free(x, z, E_FX(4), E_FX(12))) {
            continue;
        }
        vi = g_vehicle_spawn(e, x, z, heading, 0);
        if (vi < 0) {
            return;
        }
        ci = g_character_spawn(e, x, z, heading, G_CTRL_PEDESTRIAN, 0);
        if (ci < 0) {
            g_vehicle_remove(e, vi);
            return;
        }
        g_character_get(ci)->prefab = G_AI_PED_PREFAB;
        if (g_vehicle_try_enter(e, ci) != vi) {
            g_character *ch = g_character_get(ci);
            if (ch->flags & G_CHAR_IN_VEHICLE) {
                g_vehicle_exit(e, ch->vehicle);
            }
            g_character_remove(ci);
            g_vehicle_remove(e, vi);
            return;
        }
        v = g_vehicle_get(vi);
        v->brain.lane = (uint16_t)lane;
        v->brain.next_lane = G_LANE_NONE;
        v->brain.along = along;
        v->brain.mode = G_AI_DRV_LANE;
        v->brain.arg = 0;
        g_ai_s.cars_work = 1;
        return;
    }
}

/* Counts one more hidden run for slot `slot` (or resets it); 1 when the
 * limit is reached. */
static int g_ai_hidden_too_long(int slot, int hidden)
{
    if (!hidden) {
        g_ai_s.hidden[slot] = 0;
        return 0;
    }
    if (g_ai_s.hidden[slot] < 255) {
        g_ai_s.hidden[slot]++;
    }
    return g_ai_s.hidden[slot] >= G_AI_HIDDEN_LIMIT;
}

static void g_ai_spawner(e_engine *e)
{
    const e_world *w = e_engine_world(e);
    e_view view;
    g_ai_census c;
    int i, budget, ped_target, excess;
    e_fx far2 = e_fxmul(G_AI_DESPAWN_DIST, G_AI_DESPAWN_DIST);

    e_view_setup(&view, e_engine_camera(e));

    /* Despawn: too far, or hidden for too long. */
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        g_vehicle *v = g_vehicle_get(i);
        int hidden;
        if (!g_ai_owned_car(v)) {
            g_ai_s.hidden[G_MAX_CHARACTERS + i] = 0;
            continue;
        }
        hidden = g_ai_hidden(&view, v->body.x, v->body.y, v->body.z, E_FX(3));
        if (g_ai_hidden_too_long(G_MAX_CHARACTERS + i, hidden) ||
            g_ai_dist2(v->body.x, v->body.z, view.pos.x, view.pos.z) > far2) {
            g_vehicle_remove(e, i);
            g_ai_s.hidden[G_MAX_CHARACTERS + i] = 0;
        }
    }
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_character *ch = g_character_get(i);
        int hidden;
        if (g_ai_owned_corpse(ch)) {
            /* Corpses: after G_AI_CORPSE_TIME, sooner when hidden and far. */
            hidden = g_ai_hidden(&view, ch->body.x, ch->body.y, ch->body.z, E_FX(2));
            g_ai_hidden_too_long(i, hidden);
            if (ch->dead_time >= G_CHAR_DEAD_TICKS(G_AI_CORPSE_TIME) ||
                g_ai_s.hidden[i] >= G_AI_CORPSE_HIDDEN_LIMIT ||
                g_ai_dist2(ch->body.x, ch->body.z, view.pos.x, view.pos.z) > far2) {
                g_character_remove(i);
                g_ai_s.hidden[i] = 0;
            }
            continue;
        }
        if (!g_ai_owned_walker(ch)) {
            g_ai_s.hidden[i] = 0;
            continue;
        }
        hidden = g_ai_hidden(&view, ch->body.x, ch->body.y, ch->body.z, E_FX(2));
        if (g_ai_hidden_too_long(i, hidden) ||
            g_ai_dist2(ch->body.x, ch->body.z, view.pos.x, view.pos.z) > far2) {
            g_character_remove(i);
            g_ai_s.hidden[i] = 0;
        }
    }

    /* Budgets: what the spawner may own. */
    g_ai_count(&c);
    budget = G_MAX_CHARACTERS - G_AI_FREE_CHARS - c.non_ai;
    ped_target = budget - (g_ai_s.cars_work ? G_AI_CARS : c.cars);
    ped_target = ped_target < G_AI_PEDESTRIANS ? ped_target : G_AI_PEDESTRIANS;

    /* Too many pedestrians (cars came): drop one hidden one per run. */
    excess = c.walkers - ped_target;
    for (i = 0; i < G_MAX_CHARACTERS && excess > 0; i++) {
        g_character *ch = g_character_get(i);
        if (g_ai_owned_walker(ch) &&
            g_ai_hidden(&view, ch->body.x, ch->body.y, ch->body.z, E_FX(2))) {
            g_character_remove(i);
            g_ai_s.hidden[i] = 0;
            break;
        }
    }

    /* Spawn. */
    if (c.cars < G_AI_CARS && c.free_cars > G_AI_FREE_VEHICLES &&
        c.free_chars > G_AI_FREE_CHARS) {
        g_ai_spawn_car(e, &view);
        g_ai_count(&c);
    }
    if (c.walkers < ped_target && c.free_chars > G_AI_FREE_CHARS) {
        g_ai_spawn_walker(e, &view);
    }
    (void)w;
}

/* ------------------------------------------------------------------------- */
/* Hooks                                                                     */
/* ------------------------------------------------------------------------- */

void g_ai_seed(uint32_t seed)
{
    g_ai_seed_value = seed != 0 ? seed : G_AI_SEED;
}

void g_ai_set_enabled(int enabled)
{
    g_ai_enabled = (uint8_t)(enabled != 0);
}

void g_ai_init(e_engine *e)
{
    (void)e;
    memset(&g_ai_s, 0, sizeof(g_ai_s));
    g_ai_s.rng = g_ai_seed_value;
}

/* One decision for round-robin slot `slot`; 1 when a brain thought. */
static int g_ai_think_slot(e_engine *e, int slot)
{
    if (slot < G_MAX_CHARACTERS) {
        g_character *ch = g_character_get(slot);
        if (!g_ai_is_walker(ch)) {
            return 0;
        }
        g_ai_think(e, ch);
    } else {
        g_vehicle *v = g_vehicle_get(slot - G_MAX_CHARACTERS);
        g_character *driver = g_ai_ai_driver(v);
        if (driver == NULL) {
            return 0;
        }
        g_ai_drive(e, v, driver);
    }
    return 1;
}

void g_ai_update(e_engine *e, e_fx dt)
{
    const e_world *w = e_engine_world(e);
    int i, urgent = 0, thought = 0, checked;

    if (!g_ai_enabled) {
        return;
    }
    g_ai_s.time += (uint32_t)e_fxmax(dt, 0);
    g_ai_s.frame++;

    if (g_ai_s.frame % G_AI_SPAWN_PERIOD == 0) {
        g_ai_spawner(e);
    }

    /* Reflex and urgent decisions. */
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_character *ch = g_character_get(i);
        if (!g_ai_is_walker(ch)) {
            continue;
        }
        g_ai_reflex(w, ch);
        if ((ch->brain.arg & G_AI_URGENT) && urgent < G_AI_URGENT_PER_FRAME) {
            g_ai_think(e, ch);
            urgent++;
        }
    }

    /* Round robin. */
    for (checked = 0; checked < G_AI_SLOTS && thought < G_AI_THINKS_PER_FRAME; checked++) {
        int slot = g_ai_s.cursor;
        g_ai_s.cursor = (uint8_t)(slot + 1 == G_AI_SLOTS ? 0 : slot + 1);
        thought += g_ai_think_slot(e, slot);
    }
}

void g_ai_alert(e_engine *e, e_fx x, e_fx z, e_fx radius)
{
    int i;
    (void)e;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_character *ch = g_character_get(i);
        if (!g_ai_is_walker(ch) || !g_ai_within(ch->body.x, ch->body.z, x, z, radius)) {
            continue;
        }
        g_ai_flee_until(&ch->brain, G_AI_ALERT_FLEE_TIME);
        ch->brain.target_x = x;
        ch->brain.target_z = z;
        ch->brain.arg = (uint8_t)(ch->brain.arg | G_AI_ALERTED | G_AI_URGENT);
    }
}
