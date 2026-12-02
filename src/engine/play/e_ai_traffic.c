/*
 * e_ai_traffic.c - the traffic (e_ai.h, "Driver brain"): the drivers following
 * the lanes of the road graph (e_roads.h), and the part of the spawner that
 * brings and removes their vehicles.
 *
 * Lanes are straight, right-hand traffic, with a straight connector from the end
 * of a lane to the start of the next one across a node (always on road). Lane
 * ids are stored as uint16 in e_drive_brain (E_LANE_NONE = none).
 */
#include "e_ai_internal.h"
#include "e_memory.h"
#include "e_roads.h"

#include <string.h>

e_actor *e_ai_driver_of(e_engine *e, const e_vehicle *v)
{
    e_actor *d;
    if (!(v->flags & E_VEHICLE_ACTIVE)) {
        return NULL;
    }
    d = e_actor_get(e, v->driver);
    if (!e_actor_alive(d) || d->ctrl != E_CTRL_AI || !(d->flags & E_ACTOR_IN_VEHICLE)) {
        return NULL;
    }
    return d;
}

/* ------------------------------------------------------------------------- */
/* Driver brain                                                              */
/* ------------------------------------------------------------------------- */

/* The heuristics below were tuned for a car 4.2 m long; a longer vehicle adds what it
 * has more. */
#define E_TRAFFIC_CAR_HALF_L E_FX_FRAC(21, 10)

/* How much longer than the car vehicle type t is, metres (0 for a shorter one). */
static E_INLINE e_fx e_traffic_more(const e_vehicle_type *t)
{
    return e_fxmax(2 * (t->half_l - E_TRAFFIC_CAR_HALF_L), 0);
}

/* Distance to a junction at which a driver asks for its turn. */
#define E_TRAFFIC_ASK E_FX(18)

/*
 * The path of a driver, three straight segments: k[0] -> k[1] -> k[2] -> k[3].
 * For a left or right turn, k[1] = k[2] is the elbow where the lines of lane a
 * and lane b cross, so that the pursuit of a point ahead draws a round turn
 * inside the junction; otherwise (about straight on, U-turn) k[1] is the end of a,
 * k[2] the start of b, and the middle segment is the connector of e_roads.h.
 * k[0] is the start of a, k[3] the end of b.
 */
typedef struct e_traffic_path {
    e_road_lane_info a, b;
    e_fx   kx[4], kz[4];
    e_vec2 dir[3];      /* unit directions of the segments */
    e_fx   len[3];      /* their lengths (len[1] = 0 at an elbow) */
} e_traffic_path;

static void e_traffic_path_make(const e_game_data *d, int a, int b, e_traffic_path *p)
{
    e_fx cx, cz, cross, t = -1, u = -1, reach;
    e_road_lane_info_get(d, a, &p->a);
    e_road_lane_info_get(d, b, &p->b);
    reach = E_ROAD_POS_TO_FX(e_road_node_at(d, p->a.to)->radius) + 2 * p->a.width;
    p->kx[0] = p->a.x0;
    p->kz[0] = p->a.z0;
    p->kx[3] = p->b.x1;
    p->kz[3] = p->b.z1;
    p->dir[0] = e_v2(p->a.dx, p->a.dz);
    p->dir[2] = e_v2(p->b.dx, p->b.dz);
    cx = p->b.x0 - p->a.x1;
    cz = p->b.z0 - p->a.z1;
    cross = e_fxmul(p->a.dx, p->b.dz) - e_fxmul(p->a.dz, p->b.dx);
    if (e_fxabs(cross) > E_FX_FRAC(1, 4)) {
        /* Elbow: a.p1 + t a.d on the line of b, between both. */
        t = e_fxdiv(e_fxmul(cx, p->b.dz) - e_fxmul(cz, p->b.dx), cross);
        u = e_fxmul(cx - e_fxmul(t, p->a.dx), p->b.dx) +
            e_fxmul(cz - e_fxmul(t, p->a.dz), p->b.dz);
    }
    if (t > reach || u > reach) {
        /* A sharp turn: the lines cross far outside the junction. Cut it. */
        p->kx[1] = p->a.x1 + e_fxmul(reach / 2, p->a.dx);
        p->kz[1] = p->a.z1 + e_fxmul(reach / 2, p->a.dz);
        p->kx[2] = p->b.x0 - e_fxmul(reach / 2, p->b.dx);
        p->kz[2] = p->b.z0 - e_fxmul(reach / 2, p->b.dz);
        p->len[0] = p->a.length + reach / 2;
        p->len[2] = p->b.length + reach / 2;
        cx = p->kx[2] - p->kx[1];
        cz = p->kz[2] - p->kz[1];
        p->len[1] = e_vec2_length(e_v2(cx, cz));
        p->dir[1] = p->len[1] > 0 ? e_vec2_normalize(e_v2(cx, cz)) : p->dir[0];
    } else if (t >= 0 && u >= 0) {
        p->kx[1] = p->kx[2] = p->a.x1 + e_fxmul(t, p->a.dx);
        p->kz[1] = p->kz[2] = p->a.z1 + e_fxmul(t, p->a.dz);
        p->len[0] = p->a.length + t;
        p->len[1] = 0;
        p->dir[1] = p->dir[2];
        p->len[2] = p->b.length + u;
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
static void e_traffic_path_point(const e_traffic_path *p, e_fx s, e_fx *x, e_fx *z)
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

/* The segment of the path nearest to (x, z) (1 or 2; the first one counts as 1
 * past its end), and in *s the path distance of the projection. */
static int e_traffic_path_locate(const e_traffic_path *p, e_fx x, e_fx z, e_fx *s)
{
    e_fx best = E_FX_MAX, base = 0;
    int i, seg = 0;
    *s = 0;     /* every distance saturated (out of range): the path start */
    for (i = 0; i < 3; i++) {
        e_fx t = e_fxmul(x - p->kx[i], p->dir[i].x) + e_fxmul(z - p->kz[i], p->dir[i].y);
        e_fx d2;
        t = e_fxclamp(t, 0, p->len[i]);
        d2 = e_ai__dist2(x, z, p->kx[i] + e_fxmul(t, p->dir[i].x),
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
static e_fx e_traffic_along(const e_road_lane_info *l, e_fx x, e_fx z)
{
    return e_fxmul(x - l->x0, l->dx) + e_fxmul(z - l->z0, l->dz);
}

/* Where (x, z) is against the path: the segment nearest to it, its distance *s
 * along the path and *left metres to the left of it. */
static int e_traffic_path_beside(const e_traffic_path *p, e_fx x, e_fx z, e_fx *s, e_fx *left)
{
    int i = e_traffic_path_locate(p, x, z, s);
    *left = e_fxmul(x - p->kx[i], p->dir[i].y) - e_fxmul(z - p->kz[i], p->dir[i].x);
    /* Before its start or after its end the path goes on straight. */
    if (*s == 0) {
        *s = e_fxmul(x - p->kx[0], p->dir[0].x) + e_fxmul(z - p->kz[0], p->dir[0].y);
    } else if (i == 2) {
        *s = p->len[0] + p->len[1] + e_fxmul(x - p->kx[2], p->dir[2].x) +
             e_fxmul(z - p->kz[2], p->dir[2].y);
    }
    return i;
}

/* What is in the way of a vehicle. */
typedef struct e_traffic_view {
    e_fx limit;         /* speed it allows, m/s */
    e_fx parked;        /* path distance of the nearest obstacle that will not
                           move by itself, or E_FX_MAX */
    int  oncoming;      /* a vehicle uses the left of the road, or could */
} e_traffic_view;

/* A driver that attacks gets out this near to its target. */
#define E_TRAFFIC_OUT E_FX(12)

/* Nothing farther than this matters to a driver. */
#define E_TRAFFIC_SIGHT E_FX(26)

/* 1 when nobody will drive vehicle o away. */
static int e_traffic_parked(e_engine *e, const e_vehicle *o)
{
    return o->driver < 0 || !e_actor_alive(e_actor_get(e, o->driver));
}

/*
 * Looks along the path from distance s: vehicles and actors on foot within the
 * width of vehicle v, which follows the path `shift` metres to its left. The
 * path turns with the road, so what is beside a bend is not in the way.
 */
static void e_traffic_look(e_engine *e, const e_vehicle *v, const e_traffic_path *path, e_fx s,
                           e_fx shift, e_traffic_view *out)
{
    const e_play *p = e_engine_play(e);
    const e_world *w = e_engine_world(e);
    const e_traffic_config *cfg = p->ai->traffic->cfg;
    const e_vehicle_type *t = e_play__vehicle_type(p->vehicles, v);
    /* What it passes counts until it is wholly behind. */
    const e_fx behind = shift != 0 ? s - 2 * t->half_l - E_FX_ONE : s;
    int i;
    for (i = 0; i < e_play__nvehicles(p); i++) {
        const e_vehicle *o = &p->vehicles->items[i];
        const e_vehicle_type *ot;
        e_fx so, left, along, across, wide, gap;
        e_vec3 f;
        int seg, parked;
        if (o == v || !(o->flags & E_VEHICLE_ACTIVE) ||
            e_fxabs(o->body.x - v->body.x) > E_TRAFFIC_SIGHT ||
            e_fxabs(o->body.z - v->body.z) > E_TRAFFIC_SIGHT ||
            e_fxabs(o->body.y - v->body.y) > E_FX(E_ROAD_LEVEL_M)) {
            continue;
        }
        ot = e_play__vehicle_type(p->vehicles, o);
        seg = e_traffic_path_beside(path, o->body.x, o->body.z, &so, &left);
        if (so <= behind) {
            continue;
        }
        f = e_yaw_forward(o->heading);
        along = e_fxabs(e_fxmul(f.x, path->dir[seg].x) + e_fxmul(f.z, path->dir[seg].y));
        across = e_fxabs(e_fxmul(f.x, path->dir[seg].y) - e_fxmul(f.z, path->dir[seg].x));
        wide = e_fxmul(along, ot->half_w) + e_fxmul(across, ot->half_l) + t->half_w;
        parked = e_traffic_parked(e, o);
        if (so > s && e_fxabs(left - shift) < wide + E_FX_FRAC(1, 5)) {
            gap = so - s - t->half_l - e_fxmul(along, ot->half_l) - e_fxmul(across, ot->half_w) -
                  cfg->gap - (parked && shift == 0 ? cfg->pass_room : 0);
            out->limit = e_fxmin(out->limit, e_fxmax(e_fxmul(gap, E_FX_FRAC(4, 5)), 0));
        }
        if (e_fxabs(left) < wide && parked) {
            out->parked = e_fxmin(out->parked, so);
        }
        if (!parked && e_fxabs(left - path->a.width) < wide) {
            out->oncoming = 1;
        }
    }
    for (i = 0; i < e_play__nactors(p); i++) {
        const e_actor *a = &p->actors->items[i];
        e_fx so, left, gap, wide = t->half_w + E_FX_FRAC(3, 5);
        int dead;
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE)) != E_ACTOR_ACTIVE ||
            e_fxabs(a->body.x - v->body.x) > E_TRAFFIC_SIGHT ||
            e_fxabs(a->body.z - v->body.z) > E_TRAFFIC_SIGHT ||
            e_fxabs(a->body.y - v->body.y) > E_FX(E_ROAD_LEVEL_M)) {
            continue;
        }
        (void)e_traffic_path_beside(path, a->body.x, a->body.z, &so, &left);
        if (so <= behind) {
            continue;
        }
        dead = (a->flags & E_ACTOR_DEAD) != 0;
        if (!dead &&
            (e_world_cell_at_pos(w, a->body.x, a->body.z)->flags & E_CELL_CROSSING)) {
            wide = path->a.width - E_FX_HALF;   /* it is crossing: let it pass */
        }
        if (so > s && e_fxabs(left - shift) < wide) {
            gap = so - s - t->half_l - a->body.half_w - cfg->walker_gap -
                  (dead && shift == 0 ? cfg->pass_room : 0);
            out->limit = e_fxmin(out->limit, e_fxmax(e_fxmul(gap, E_FX_FRAC(4, 5)), 0));
        }
        if (dead && e_fxabs(left) < wide) {
            out->parked = e_fxmin(out->parked, so);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Taking turns at the junctions                                             */
/* ------------------------------------------------------------------------- */

/* The corners of a way through a junction, relative to its node. */
static void e_traffic_way(const e_road_node *n, const e_traffic_path *p, e_vec2 w[4])
{
    const e_fx ox = E_ROAD_POS_TO_FX(n->x), oz = E_ROAD_POS_TO_FX(n->z);
    w[0] = e_v2(p->a.x1 - ox, p->a.z1 - oz);
    w[1] = e_v2(p->kx[1] - ox, p->kz[1] - oz);
    w[2] = e_v2(p->kx[2] - ox, p->kz[2] - oz);
    w[3] = e_v2(p->b.x0 - ox, p->b.z0 - oz);
}

/* On which side of the line from a to b is c. */
static int e_traffic_side(e_vec2 a, e_vec2 b, e_vec2 c)
{
    e_fx v = e_fxmul(b.x - a.x, c.y - a.y) - e_fxmul(b.y - a.y, c.x - a.x);
    return v > 0 ? 1 : v < 0 ? -1 : 0;
}

/* 1 when the ways p and q through node n meet. */
static int e_traffic_ways_meet(const e_road_node *n, const e_traffic_path *p,
                               const e_traffic_path *q)
{
    e_vec2 a[4], b[4];
    int i, j;
    e_traffic_way(n, p, a);
    e_traffic_way(n, q, b);
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            if (e_traffic_side(a[i], a[i + 1], b[j]) != e_traffic_side(a[i], a[i + 1], b[j + 1]) &&
                e_traffic_side(b[j], b[j + 1], a[i]) != e_traffic_side(b[j], b[j + 1], a[i + 1])) {
                return 1;
            }
        }
    }
    return 0;
}

/* 1 when vehicle v, at the end of path->a, may enter the junction: nobody that
 * has the right to cross it is in its way, and it would not stop inside. */
static int e_traffic_may_enter(e_engine *e, const e_vehicle *v, const e_traffic_path *path)
{
    const e_play *p = e_engine_play(e);
    const e_game_data *d = e_engine_world(e)->data;
    const e_vehicle_type *t = e_play__vehicle_type(p->vehicles, v);
    const unsigned node = path->a.to;
    const e_road_node *n = e_road_node_at(d, (int)node);
    const e_drive_brain *br = &v->brain;
    int i;
    for (i = 0; i < e_play__nvehicles(p); i++) {
        const e_vehicle *o = &p->vehicles->items[i];
        const e_drive_brain *ob = &o->brain;
        e_traffic_path other;
        if (o == v || !(o->flags & E_VEHICLE_ACTIVE)) {
            continue;
        }
        if (e_fxabs(o->speed) < E_FX_ONE &&
            e_ai__within(o->body.x, o->body.z, path->b.x0, path->b.z0, 2 * t->half_l)) {
            return 0;       /* no room on the other side */
        }
        if (ob->hold != node || e_ai_driver_of(e, o) == NULL || ob->wait > E_AI_TURN_THINKS) {
            continue;
        }
        if (ob->lane == E_LANE_NONE || ob->next_lane == E_LANE_NONE ||
            e_road_lane_at(d, ob->lane)->to != node) {
            /* On its way out: only who goes to the same lane waits. */
            if (ob->lane == br->next_lane) {
                return 0;
            }
            continue;
        }
        if (ob->lane == br->lane) {
            continue;       /* one behind the other */
        }
        if (ob->next_lane == br->next_lane) {
            return 0;
        }
        e_traffic_path_make(d, ob->lane, ob->next_lane, &other);
        if (e_traffic_ways_meet(n, path, &other)) {
            return 0;
        }
    }
    return 1;
}

/* 1 when it can reverse a little. */
static int e_traffic_clear_behind(e_engine *e, const e_vehicle *v)
{
    const e_play *p = e_engine_play(e);
    e_vec3 f = e_yaw_forward(v->heading);
    e_fx reach = 2 * e_vehicle_type_of(e, v)->half_l;
    e_fx x = v->body.x - e_fxmul(f.x, reach), z = v->body.z - e_fxmul(f.z, reach);
    int i;
    for (i = 0; i < e_play__nvehicles(p); i++) {
        const e_vehicle *o = &p->vehicles->items[i];
        if (o != v && (o->flags & E_VEHICLE_ACTIVE) &&
            e_ai__within(o->body.x, o->body.z, x, z, reach / 2 + E_FX_ONE)) {
            return 0;
        }
    }
    for (i = 0; i < e_play__nactors(p); i++) {
        const e_actor *a = &p->actors->items[i];
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE)) == E_ACTOR_ACTIVE &&
            e_ai__within(a->body.x, a->body.z, x, z, reach / 2 + E_FX_ONE)) {
            return 0;
        }
    }
    return 1;
}

/* The speed the junction at the end of path->a allows, `left` metres before it.
 * The driver asks for its turn; the first to ask has it. */
static e_fx e_traffic_turns(e_engine *e, e_vehicle *v, const e_traffic_path *path, e_fx left,
                            e_fx limit)
{
    const e_traffic_config *cfg = e_ai__module(e)->traffic->cfg;
    const e_road_node *n = e_road_node_at(e_engine_world(e)->data, path->a.to);
    e_drive_brain *br = &v->brain;
    if ((n->flags & (E_ROAD_NODE_JUNCTION | E_ROAD_NODE_NO_TURNS)) != E_ROAD_NODE_JUNCTION ||
        br->hold == path->a.to ||
        left > E_TRAFFIC_ASK + e_traffic_more(e_vehicle_type_of(e, v))) {
        return limit;
    }
    if (e_traffic_may_enter(e, v, path) || br->wait >= E_AI_TURN_THINKS ||
        (br->flags & E_AI_DRIVE_PANIC)) {
        br->hold = path->a.to;
        br->wait = 0;
        return limit;
    }
    left -= cfg->stop_back + e_vehicle_type_of(e, v)->half_l;
    if (v->speed < E_FX_ONE) {
        br->wait++;
    }
    return e_fxmin(limit, e_fxmax(e_fxmul(left, E_FX_FRAC(4, 5)), 0));
}

/* ------------------------------------------------------------------------- */
/* Orders                                                                    */
/* ------------------------------------------------------------------------- */

/* The lane nearest to the point of an order, whatever its direction. */
static int e_traffic_lane_of(e_engine *e, e_fx x, e_fx z)
{
    const e_world *w = e_engine_world(e);
    e_fx y = e_cell_top(e_world_cell_at_pos(w, x, z)), best_d = E_FX_MAX;
    int h, best = E_ROAD_NONE;
    for (h = 0; h < 4; h++) {
        e_fx along = 0, px, pz, d2;
        int lane = e_road_nearest_lane(w->data, x, y, z, (e_angle)((unsigned)h * E_ANGLE_QUARTER),
                                       E_FX(48), &along);
        if (lane == E_ROAD_NONE) {
            continue;
        }
        e_road_lane_point(w->data, lane, along, &px, &pz, NULL);
        d2 = e_ai__dist2(x, z, px, pz);
        if (d2 < best_d) {
            best_d = d2;
            best = lane;
        }
    }
    return best;
}

/* The lane to take at the end of `lane`: the way of the order, else any. */
static int e_traffic_next(e_engine *e, int driver, int lane)
{
    struct e_ai *ai = e_ai__module(e);
    const e_game_data *d = e_engine_world(e)->data;
    const e_ai_walker *w = &ai->walkers[driver];
    const unsigned choice = e_ai__rand(ai);
    int i, next, n = e_road_exit_count(d, lane);
    if ((w->order != E_AI_ORDER_GOTO && w->order != E_AI_ORDER_FOLLOW &&
         w->order != E_AI_ORDER_ATTACK) || w->cx < 0) {
        return e_road_next_lane(d, lane, choice);
    }
    for (i = 0; i < n; i++) {
        if (e_road_next_lane(d, lane, (unsigned)i) == w->cx) {
            return w->cx;
        }
    }
    next = e_road_lane_at(d, lane)->to == e_road_lane_at(d, w->cx)->from
               ? E_ROAD_NONE
               : e_road_lane_towards(d, lane, e_road_lane_at(d, w->cx)->from);
    if (next == E_ROAD_NONE) {
        /* It comes from the other side: round, and back. */
        next = e_road_lane_towards(d, lane, e_road_lane_at(d, w->cx)->to);
    }
    return next != E_ROAD_NONE ? next : e_road_next_lane(d, lane, choice);
}

/* 1 when a driver that attacks goes on on foot: its target does not drive, and it
 * is near it, or at the point of the road nearest to it. */
static int e_traffic_get_out(e_engine *e, const e_vehicle *v, const e_ai_walker *w,
                             const e_actor *t)
{
    const e_game_data *d = e_engine_world(e)->data;
    e_road_lane_info l;
    e_fx x, z;
    if (t->flags & E_ACTOR_IN_VEHICLE) {
        return 0;
    }
    if (w->cx < 0 || e_ai__within(v->body.x, v->body.z, t->body.x, t->body.z, E_TRAFFIC_OUT)) {
        return e_ai__within(v->body.x, v->body.z, t->body.x, t->body.z, E_TRAFFIC_OUT);
    }
    e_road_lane_info_get(d, w->cx, &l);
    e_road_lane_point(d, w->cx, e_fxclamp(e_traffic_along(&l, t->body.x, t->body.z), 0, l.length),
                      &x, &z, NULL);
    return e_ai__within(v->body.x, v->body.z, x, z, E_FX(6));
}

/* Carries out the order of a driver; 1 when it must stop. */
static int e_traffic_obey(e_engine *e, e_vehicle *v, int driver)
{
    struct e_ai *ai = e_ai__module(e);
    e_ai_walker *w = &ai->walkers[driver];
    const e_actor *t;
    if (w->order == E_AI_ORDER_WANDER) {
        return 0;
    }
    if (w->order == E_AI_ORDER_STAY || w->state != E_AI_ORDER_BUSY) {
        return 1;
    }
    if (w->order == E_AI_ORDER_FLEE) {
        v->brain.flags |= E_AI_DRIVE_PANIC;
        if (!e_ai__within(v->body.x, v->body.z, w->x, w->z, E_FX(40))) {
            v->brain.flags = (uint8_t)(v->brain.flags & ~E_AI_DRIVE_PANIC);
            w->state = E_AI_ORDER_DONE;
        }
        return w->state == E_AI_ORDER_DONE;
    }
    if (w->order == E_AI_ORDER_FOLLOW || w->order == E_AI_ORDER_ATTACK) {
        e_fx x, z;
        t = e_actor_get(e, w->target);
        if (!e_actor_alive(t)) {
            w->state = t != NULL && w->order == E_AI_ORDER_ATTACK ? E_AI_ORDER_DONE
                                                                  : E_AI_ORDER_FAILED;
            return 1;
        }
        x = t->body.x;
        z = t->body.z;
        if ((t->flags & E_ACTOR_IN_VEHICLE) && t->vehicle >= 0) {
            x = e_vehicle_get(e, t->vehicle)->body.x;
            z = e_vehicle_get(e, t->vehicle)->body.z;
        }
        if (w->cx < 0 || !e_ai__within(x, z, w->x, w->z, E_FX(8))) {
            w->x = x;
            w->z = z;
            w->cx = -1;
        }
        if (w->order == E_AI_ORDER_ATTACK && e_traffic_get_out(e, v, w, t)) {
            e_actor_get(e, driver)->intent.buttons =
                v->speed < E_FX_HALF && v->speed > -E_FX_HALF ? E_INTENT_USE : 0u;
            return 1;
        }
    }
    if (w->cx < 0) {
        w->cx = (int16_t)e_traffic_lane_of(e, w->x, w->z);
        if (w->cx < 0) {
            w->state = w->order == E_AI_ORDER_GOTO ? E_AI_ORDER_FAILED : E_AI_ORDER_BUSY;
            return 1;
        }
        if (v->brain.mode == E_AI_DRIVE_LANE && v->brain.hold == E_LANE_NONE) {
            v->brain.next_lane = E_LANE_NONE;
        }
        if (w->order == E_AI_ORDER_GOTO) {
            /* The point of the road beside it. */
            const e_game_data *d = e_engine_world(e)->data;
            e_road_lane_info l;
            e_road_lane_info_get(d, w->cx, &l);
            e_road_lane_point(d, w->cx, e_traffic_along(&l, w->x, w->z), &w->x, &w->z, NULL);
        }
    }
    /* There: on its lane, level with the point, or on the other one beside. */
    if (e_ai__within(v->body.x, v->body.z, w->x, w->z, E_FX(9)) &&
        v->brain.mode == E_AI_DRIVE_LANE) {
        e_road_lane_info l;
        e_fx ahead;
        e_road_lane_info_get(e_engine_world(e)->data, v->brain.lane, &l);
        ahead = e_fxmul(w->x - v->body.x, l.dx) + e_fxmul(w->z - v->body.z, l.dz);
        if (w->order != E_AI_ORDER_GOTO) {
            return 1;
        }
        if (ahead < E_FX(3)) {
            w->state = E_AI_ORDER_DONE;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Speed                                                                     */
/* ------------------------------------------------------------------------- */

/* The brake of a stop, proportional to the speed: held until the next decision
 * (a few tenths of a second) it never pushes the vehicle into reverse. */
static e_fx e_traffic_stop_move(const e_vehicle *v)
{
    /* Braking at 12 m/s^2 * |move| for ~0.25 s takes 0.6 * speed off. */
    return v->speed > E_FX_FRAC(1, 5) ? -e_fxmin(e_fxmul(v->speed, E_FX_FRAC(1, 5)), E_FX_ONE)
                                      : 0;
}

/* The move that keeps the vehicle at `want` m/s: move > 0 asks e_vehicle_step
 * for a fraction of the top speed (it accelerates up to it, or coasts down to
 * it); a vehicle well above `want` brakes. */
static e_fx e_traffic_speed_move(const e_vehicle_type *t, const e_vehicle *v, e_fx want)
{
    e_fx over = v->speed - want;
    if (over > E_FX(1)) {
        return -e_fxmin(e_fxmul(over, E_FX_FRAC(1, 5)), E_FX_ONE);
    }
    return e_fxclamp(e_fxdiv(want, t->max_speed), 0, E_FX_ONE);
}

/* Brake to a stop (never into reverse). */
static void e_traffic_brake(const e_vehicle *v, e_intent *it)
{
    memset(it, 0, sizeof(*it));
    it->move = e_traffic_stop_move(v);
}

/* 1 when the point `dist` metres ahead of the vehicle's centre (behind when
 * negative) is on the road that stops at the end node of lane `l`. */
static int e_traffic_road_at(const e_game_data *d, const e_road_lane_info *l,
                             const e_vehicle *v, e_fx dist)
{
    const e_road_node *n = e_road_node_at(d, l->to);
    e_vec3 f = e_yaw_forward(v->heading);
    e_fx x = v->body.x + e_fxmul(f.x, dist) - E_ROAD_POS_TO_FX(n->x);
    e_fx z = v->body.z + e_fxmul(f.z, dist) - E_ROAD_POS_TO_FX(n->z);
    e_fx r = E_ROAD_POS_TO_FX(n->radius);
    return e_fxmul(x, l->dx) + e_fxmul(z, l->dz) < r &&
           e_fxabs(e_fxmul(x, l->dz) - e_fxmul(z, l->dx)) < r;
}

/* The three-point turn at the end of lane `from`. Returns 1 while
 * it goes on. */
static int e_traffic_uturn(e_engine *e, e_vehicle *v, e_intent *it,
                           const e_road_lane_info *from)
{
    const e_traffic_config *cfg = e_ai__module(e)->traffic->cfg;
    const e_vehicle_type *t = e_vehicle_type_of(e, v);
    const e_game_data *d = e_engine_world(e)->data;
    e_drive_brain *br = &v->brain;
    int32_t turned = (int16_t)(e_angle)(v->heading - from->heading);
    const e_fx reach = t->half_l + E_FX(1);
    memset(it, 0, sizeof(*it));
    if (turned < 0) {
        turned += 65536;   /* the turn is to the left, CCW */
    }
    if (turned >= E_ANGLE_DEG(150) && turned < E_ANGLE_DEG(300)) {
        return 0;
    }
    if (br->timer == 0) {
        if (turned >= E_ANGLE_DEG(85) || !e_traffic_road_at(d, from, v, reach)) {
            br->timer = 1;
        } else {
            it->turn = E_FX_ONE;
            it->move = e_traffic_speed_move(t, v, cfg->uturn_speed);
            return 1;
        }
    }
    if (!e_traffic_road_at(d, from, v, -reach)) {
        br->timer = 0;      /* the back is at the edge: forwards again */
        it->turn = E_FX_ONE;
        it->move = e_traffic_speed_move(t, v, cfg->uturn_speed);
        return 1;
    }
    it->turn = -E_FX_ONE;
    /* Brake, then reverse at |move| * max_reverse. */
    it->move = v->speed > E_FX_FRAC(1, 5) ? -E_FX_ONE
                                          : -e_fxdiv(cfg->uturn_speed, t->max_reverse);
    return 1;
}

void e_ai_drive(e_engine *e, e_vehicle *v, e_actor *driver)
{
    struct e_ai *ai = e_ai__module(e);
    const e_game_data *d = e_engine_world(e)->data;
    const e_traffic_config *cfg;
    const e_vehicle_type *t;
    e_drive_brain *br = &v->brain;
    e_intent *it = &driver->intent;
    e_traffic_path path;
    e_traffic_view view;
    e_fx s, look, tx, tz, want, left, shift;
    int32_t err;
    int di;
    e_road_turn_kind turn;

    if (ai == NULL || ai->traffic == NULL) {
        return;
    }
    cfg = ai->traffic->cfg;
    t = e_vehicle_type_of(e, v);
    di = e_actor_index(e, driver);

    /* The actor's own brain restarts when it gets out. */
    memset(&driver->brain, 0, sizeof(driver->brain));

    if (br->mode == E_AI_DRIVE_NEW || br->mode == E_AI_DRIVE_LOST || br->lane == E_LANE_NONE ||
        (int)br->lane >= e_road_lane_count(d)) {
        e_fx along = 0;
        int lane = e_road_nearest_lane(d, v->body.x, v->body.y, v->body.z, v->heading, cfg->lane_search,
                                       &along);
        if (lane == E_ROAD_NONE) {
            /* Across the road, or far from it: any lane around. */
            lane = e_traffic_lane_of(e, v->body.x, v->body.z);
            if (lane != E_ROAD_NONE) {
                e_road_lane_info l;
                e_road_lane_info_get(d, lane, &l);
                along = e_fxclamp(e_traffic_along(&l, v->body.x, v->body.z), 0, l.length);
            }
        }
        if (lane == E_ROAD_NONE) {
            br->mode = E_AI_DRIVE_LOST;
            br->lane = E_LANE_NONE;
            e_traffic_brake(v, it);
            return;
        }
        br->lane = (uint16_t)lane;
        br->next_lane = E_LANE_NONE;
        br->along = along;
        br->mode = E_AI_DRIVE_LANE;
        br->arg = 0;
        br->hold = E_LANE_NONE;
        br->wait = 0;
        br->flags = (uint8_t)(br->flags & ~E_AI_DRIVE_PASS);
    }
    if (br->mode == E_AI_DRIVE_BACK) {
        if (br->timer > 0 && e_traffic_clear_behind(e, v)) {
            br->timer--;
            memset(it, 0, sizeof(*it));
            it->move = -e_fxdiv(cfg->uturn_speed, t->max_reverse);
            return;
        }
        br->mode = E_AI_DRIVE_LANE;
        br->timer = 0;
    }
    if (e_traffic_obey(e, v, di)) {
        const uint16_t out = it->buttons & E_INTENT_USE;
        e_traffic_brake(v, it);
        it->buttons = out;
        return;
    }
    if (br->next_lane == E_LANE_NONE) {
        br->next_lane = (uint16_t)e_traffic_next(e, di, br->lane);
    }
    e_traffic_path_make(d, br->lane, br->next_lane, &path);

    /* Where the vehicle is on its path; the lane switch past the node. */
    if (br->mode == E_AI_DRIVE_LANE) {
        br->along = e_traffic_along(&path.a, v->body.x, v->body.z);
        if (br->along >= path.a.length) {
            br->mode = E_AI_DRIVE_NODE;
        }
    }
    if (br->mode == E_AI_DRIVE_NODE &&
        e_road_turn(d, br->lane, br->next_lane) == E_ROAD_UTURN) {
        br->mode = E_AI_DRIVE_UTURN;
        br->timer = 0;
    }
    if (br->mode == E_AI_DRIVE_UTURN) {
        if (e_traffic_uturn(e, v, it, &path.a)) {
            return;
        }
        br->lane = br->next_lane;
        br->next_lane = (uint16_t)e_traffic_next(e, di, br->lane);
        e_traffic_path_make(d, br->lane, br->next_lane, &path);
        br->mode = E_AI_DRIVE_LANE;
        br->along = e_traffic_along(&path.a, v->body.x, v->body.z);
        br->timer = 0;
    }
    if (br->mode == E_AI_DRIVE_NODE) {
        /* Across the node: lane b once the vehicle is nearest to its
         * segment. */
        if (e_traffic_path_locate(&path, v->body.x, v->body.z, &s) == 2) {
            br->lane = br->next_lane;
            br->next_lane = (uint16_t)e_traffic_next(e, di, br->lane);
            e_traffic_path_make(d, br->lane, br->next_lane, &path);
            br->mode = E_AI_DRIVE_LANE;
            br->along = e_traffic_along(&path.a, v->body.x, v->body.z);
            s = br->along;
        } else {
            br->along = s;
        }
    } else {
        s = br->along;
    }
    /* Too far from the lane (pushed, or the player drove it away): find the
     * nearest lane again at the next decision. */
    if (br->mode == E_AI_DRIVE_LANE && br->along > 0 && br->along < path.a.length &&
        e_fxabs(e_fxmul(v->body.x - path.a.x0, path.a.dz) -
                e_fxmul(v->body.z - path.a.z0, path.a.dx)) > E_FX(6) + e_traffic_more(t)) {
        br->mode = E_AI_DRIVE_LOST;
    }

    /* The junction it came from is behind. */
    if (br->mode == E_AI_DRIVE_LANE && br->hold != E_LANE_NONE && br->hold != path.a.to &&
        br->along > t->half_l + E_FX_ONE) {
        br->hold = E_LANE_NONE;
        br->wait = 0;
    }
    left = br->mode == E_AI_DRIVE_NODE ? 0 : e_fxmax(path.a.length - s, 0);

    look = cfg->look + e_fxmul(e_fxmax(v->speed, 0), E_FX_HALF);

    /* Speed: the road's, slower for a turn ahead and across the node. */
    want = path.a.speed > 0 ? e_fxmin(cfg->cruise_speed, path.a.speed) : cfg->cruise_speed;
    if (ai->walkers[di].flags & E_AI_ORDER_RUN) {
        want = e_fxmul(want, E_FX_FRAC(3, 2));
    }
    if (br->flags & E_AI_DRIVE_PANIC) {
        want = e_fxmul(cfg->cruise_speed, E_FX_FRAC(3, 2));
        /* It calms down little by little (timer counts decisions). */
        if (br->timer > 0) {
            br->timer--;
        } else if (ai->walkers[di].order != E_AI_ORDER_FLEE) {
            br->flags = (uint8_t)(br->flags & ~E_AI_DRIVE_PANIC);
        }
    }
    turn = e_road_turn(d, br->lane, br->next_lane);
    if (turn != E_ROAD_STRAIGHT) {
        /* More than 100 degrees: as slowly as a U-turn, and closer to the way. */
        const int32_t bend = (int16_t)(e_angle)(path.b.heading - path.a.heading);
        const int sharp = turn == E_ROAD_UTURN || bend > E_ANGLE_DEG(100) ||
                          bend < -E_ANGLE_DEG(100);
        e_fx slow = sharp ? cfg->uturn_speed : cfg->turn_speed;
        if (sharp && left < E_FX(8) + e_traffic_more(t)) {
            look = e_fxmul(look, E_FX_FRAC(1, 2));
        }
        want = e_fxmin(want, slow + e_fxmul(left, E_FX_FRAC(3, 5)));
    }

    /* What is in the way. Something parked: round it by the left of the road
     * when nobody comes. */
    shift = (br->flags & E_AI_DRIVE_PASS) ? path.a.width : 0;
    view.limit = want;
    view.parked = E_FX_MAX;
    view.oncoming = 0;
    e_traffic_look(e, v, &path, s, shift, &view);
    if (br->flags & E_AI_DRIVE_PASS) {
        if (view.parked > s + E_FX(10) + e_traffic_more(t) || br->mode != E_AI_DRIVE_LANE) {
            br->flags = (uint8_t)(br->flags & ~E_AI_DRIVE_PASS);
        }
    } else if (view.parked < s + E_FX(14) + e_traffic_more(t) && view.limit < E_FX(2) &&
               br->mode == E_AI_DRIVE_LANE &&
               left > view.parked - s + E_FX(6) + e_traffic_more(t) &&
               e_road_lane_at(d, br->lane)->reverse != E_ROAD_NO_LANE && !view.oncoming) {
        if (++br->wait >= E_AI_PASS_THINKS) {
            br->wait = 0;
            br->flags |= E_AI_DRIVE_PASS;
            shift = path.a.width;
            view.limit = cfg->turn_speed;
        }
    }
    if (br->flags & E_AI_DRIVE_PASS) {
        view.limit = e_fxmin(view.limit, cfg->turn_speed);
    }
    if (br->mode == E_AI_DRIVE_LANE) {
        view.limit = e_traffic_turns(e, v, &path, left, view.limit);
    } else if (br->hold == path.a.to && v->speed < E_FX_HALF && br->wait < 255) {
        br->wait++;     /* stuck inside: after a while the others go */
        /* Two that wait for each other: one backs out, not both at once. */
        if (br->wait % E_AI_TURN_THINKS == E_AI_BACK_THINKS + (di & 7) &&
            e_traffic_clear_behind(e, v)) {
            br->mode = E_AI_DRIVE_BACK;
            br->timer = E_AI_BACK_FOR;
        }
    }

    /* Steering towards the look-ahead point. */
    e_traffic_path_point(&path, s + look, &tx, &tz);
    if (shift != 0) {
        tx += e_fxmul(shift, path.a.dz);
        tz -= e_fxmul(shift, path.a.dx);
    }
    err = (int16_t)(e_angle)(e_ai__yaw_of(tx - v->body.x, tz - v->body.z) - v->heading);
    if (err > E_ANGLE_DEG(60) || err < -E_ANGLE_DEG(60)) {
        view.limit = e_fxmin(view.limit, cfg->uturn_speed);
    } else if (err > E_ANGLE_DEG(20) || err < -E_ANGLE_DEG(20)) {
        view.limit = e_fxmin(view.limit, cfg->turn_speed);
    }

    memset(it, 0, sizeof(*it));
    it->turn = e_fxclamp((e_fx)(((int64_t)err * E_FX_ONE) / E_ANGLE_DEG(30)), -E_FX_ONE,
                         E_FX_ONE);
    if (view.limit < E_FX(1)) {
        it->move = e_traffic_stop_move(v);
    } else {
        it->move = e_traffic_speed_move(t, v, view.limit);
    }

    /* Stuck: wants to go, does not move. */
    if (view.limit > E_FX(2) && v->speed < E_FX_HALF) {
        if (++br->arg == E_AI_BACK_THINKS && br->mode == E_AI_DRIVE_LANE &&
            e_traffic_clear_behind(e, v)) {
            br->mode = E_AI_DRIVE_BACK;
            br->timer = E_AI_BACK_FOR;
        } else if (br->arg >= E_AI_STUCK_THINKS) {
            br->arg = 0;
            br->mode = E_AI_DRIVE_LOST;
        }
    } else {
        br->arg = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Spawner                                                                   */
/* ------------------------------------------------------------------------- */

/* 1 for a vehicle the spawner owns (and may despawn). */
static int e_traffic_owns(e_engine *e, const e_vehicle *v)
{
    const e_actor *d;
    if ((v->flags & (E_VEHICLE_ACTIVE | E_VEHICLE_PERSISTENT | E_VEHICLE_LAST_DRIVEN)) !=
        E_VEHICLE_ACTIVE) {
        return 0;
    }
    d = e_actor_get(e, v->driver);
    return d == NULL || (e_actor_can_despawn(d) && d->ctrl == E_CTRL_AI);
}

static void e_traffic_despawn(e_engine *e, const e_view *view)
{
    const struct e_ai *ai = e_ai__module(e);
    uint8_t *hidden_runs = ai->traffic->hidden;
    int i, n = e_vehicle_capacity(e);
    for (i = 0; i < n; i++) {
        const e_vehicle *v = e_vehicle_get(e, i);
        int hidden;
        if (!e_traffic_owns(e, v)) {
            hidden_runs[i] = 0;
            continue;
        }
        hidden = e_ai__hidden(ai, view, v->body.x, v->body.y, v->body.z,
                              E_FX(3) + e_traffic_more(e_vehicle_type_of(e, v)));
        if (e_ai__hidden_too_long(&hidden_runs[i], hidden, ai->cfg->hidden_limit) ||
            e_ai__too_far(ai, e_engine_world(e), view, v->body.x, v->body.z)) {
            e_vehicle_remove(e, i);
            hidden_runs[i] = 0;
        }
    }
}

static void e_traffic_count(e_engine *e, e_ai_census *c)
{
    int i, n = e_vehicle_capacity(e);
    for (i = 0; i < n; i++) {
        const e_vehicle *v = e_vehicle_get(e, i);
        if (!(v->flags & E_VEHICLE_ACTIVE)) {
            c->free_vehicles++;
        } else if (e_traffic_owns(e, v)) {
            c->vehicles++;
        }
    }
}

/* A vehicle on a random lane point out of view, with a new driver. */
static int e_traffic_bring(e_engine *e, const e_view *view, int vehicle_type, int actor_type,
                           uint8_t flags)
{
    struct e_ai *ai = e_ai__module(e);
    const e_traffic_config *cfg = ai->traffic->cfg;
    const e_world *w = e_engine_world(e);
    const e_game_data *d = w->data;
    const uint32_t nx = (uint32_t)(w->active_x1 - w->active_x0);
    const uint32_t nz = (uint32_t)(w->active_z1 - w->active_z0);
    int t;
    if (e_road_lane_count(d) <= 0 || nx == 0 || nz == 0) {
        return -1;
    }
    for (t = 0; t < ai->cfg->spawn_tries; t++) {
        /* A lane of the active chunks: the rest of the map is out of reach. */
        const uint16_t *list = NULL;
        int c = (w->active_z0 + (int)e_ai__rand_below(ai, nz)) * d->chunks_w + w->active_x0 +
                (int)e_ai__rand_below(ai, nx);
        int n = e_road_chunk_lanes(d, c, &list);
        int lane;
        e_fx len, along, x, z;
        e_angle heading;
        int vi, ci;
        e_vehicle *v;
        if (n == 0) {
            continue;
        }
        lane = list[e_ai__rand_below(ai, (uint32_t)n)];
        len = e_road_lane_length(d, lane);
        if (len < E_FX(8)) {
            continue;
        }
        along = E_FX(3) + (e_fx)e_ai__rand_below(ai, (uint32_t)(len - E_FX(6)));
        e_road_lane_point(d, lane, along, &x, &z, &heading);
        /* Under a bridge it would land on the deck. */
        if (e_fxabs(e_world_height_at(w, x, z) - e_road_lane_height(d, lane, along)) >
            E_FX(E_ROAD_LEVEL_M)) {
            continue;
        }
        if (!e_ai__spawn_place(ai, w, view, x, z, E_FX(3)) ||
            !e_ai__place_free(e, x, z, E_FX(4), E_FX(12))) {
            continue;
        }
        if (vehicle_type < 0) {
            vehicle_type = e_ai__pick(e, 1, cfg->vehicle_types, cfg->nvehicle_types);
        }
        {
            /* A long one needs more room, and more of the lane. */
            const e_fx more = e_traffic_more(&e_engine_play(e)->vehicles->cfg->types[vehicle_type]);
            if (more > 0 && (along < E_FX(3) + more / 2 || along > len - E_FX(3) - more / 2 ||
                             !e_ai__spawn_place(ai, w, view, x, z, E_FX(3) + more) ||
                             !e_ai__place_free(e, x, z, E_FX(4) + more, E_FX(12) + 2 * more))) {
                continue;
            }
        }
        vi = e_vehicle_spawn(e, vehicle_type, x, z, heading,
                             (flags & E_ACTOR_PERSISTENT) ? E_VEHICLE_PERSISTENT : 0);
        if (vi < 0) {
            return -1;
        }
        if (actor_type < 0) {
            actor_type = e_ai__pick(e, 0, cfg->driver_types, cfg->ndriver_types);
        }
        ci = e_actor_spawn(e, actor_type, x, z, heading, E_CTRL_AI, flags);
        if (ci < 0) {
            e_vehicle_remove(e, vi);
            return -1;
        }
        if (e_vehicle_try_enter(e, ci) != vi) {
            const e_actor *a = e_actor_get(e, ci);
            if (a->flags & E_ACTOR_IN_VEHICLE) {
                e_vehicle_exit(e, a->vehicle);
            }
            e_actor_remove(e, ci);
            e_vehicle_remove(e, vi);
            return -1;
        }
        v = e_vehicle_get(e, vi);
        v->brain.lane = (uint16_t)lane;
        v->brain.next_lane = E_LANE_NONE;
        v->brain.along = along;
        v->brain.mode = E_AI_DRIVE_LANE;
        v->brain.arg = 0;
        v->brain.hold = E_LANE_NONE;
        ai->traffic->spawned = 1;
        return ci;
    }
    return -1;
}

static int e_traffic_spawn(e_engine *e, const e_view *view, const e_ai_census *c)
{
    const struct e_ai *ai = e_ai__module(e);
    const e_traffic_config *cfg = ai->traffic->cfg;
    if (c->vehicles >= cfg->vehicles || c->free_vehicles <= cfg->free_vehicles ||
        c->free_actors <= ai->cfg->free_actors) {
        return 0;
    }
    (void)e_traffic_bring(e, view, -1, -1, 0);
    return 1;
}

static void e_traffic_clear(e_engine *e)
{
    const struct e_ai *ai = e_ai__module(e);
    int i, n = e_vehicle_capacity(e);
    for (i = 0; i < n; i++) {
        if (e_traffic_owns(e, e_vehicle_get(e, i))) {
            e_vehicle_remove(e, i);
        }
        ai->traffic->hidden[i] = 0;
    }
}

static int e_traffic_think(e_engine *e, int i)
{
    e_vehicle *v = e_vehicle_get(e, i);
    e_actor *driver = e_ai_driver_of(e, v);
    if (driver == NULL) {
        return 0;
    }
    e_ai_drive(e, v, driver);
    return 1;
}

static void e_traffic_alert(e_engine *e, e_fx x, e_fx z, e_fx radius)
{
    int i, n = e_vehicle_capacity(e);
    for (i = 0; i < n; i++) {
        e_vehicle *v = e_vehicle_get(e, i);
        const e_actor *d = e_ai_driver_of(e, v);
        if (d != NULL && v->brain.mode != E_AI_DRIVE_UTURN &&
            !(e_ai__module(e)->walkers[v->driver].flags & E_AI_ORDER_CALM) &&
            e_ai__within(v->body.x, v->body.z, x, z, radius)) {
            v->brain.flags |= E_AI_DRIVE_PANIC;
            v->brain.timer = E_AI_PANIC_THINKS;
        }
    }
}

static void e_traffic_reset(e_engine *e)
{
    e_traffic *t = e_ai__module(e)->traffic;
    memset(t->hidden, 0, (size_t)e_vehicle_capacity(e));
    t->spawned = 0;
}

/* ------------------------------------------------------------------------- */
/* Module                                                                    */
/* ------------------------------------------------------------------------- */

static const e_traffic_ops e_traffic_module_ops = {
    e_traffic_reset, e_traffic_despawn, e_traffic_count, e_traffic_spawn, e_traffic_bring,
    e_traffic_clear, e_traffic_think, e_traffic_alert
};

/* 1 when the n >= 1 listed types are all below ntypes. */
static int e_traffic_types_ok(const uint8_t *list, int n, int ntypes)
{
    int i;
    if (list == NULL || n == 0) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        if (list[i] >= ntypes) {
            return 0;
        }
    }
    return 1;
}

int e_ai_traffic_init(e_engine *e, const e_traffic_config *cfg)
{
    e_play *p = e_engine_play(e);
    e_arena *arena = e_mem_persistent();
    e_traffic *t;
    size_t mark;

    if (cfg == NULL || p->ai == NULL || p->ai->traffic != NULL || p->vehicles == NULL ||
        e_mem_is_sealed() || !e_traffic_types_ok(cfg->vehicle_types, cfg->nvehicle_types,
                            p->vehicles->cfg->ntypes) ||
        !e_traffic_types_ok(cfg->driver_types, cfg->ndriver_types, p->actors->cfg->ntypes)) {
        return 0;
    }
    mark = e_arena_mark(arena);
    t = E_ARENA_NEW(arena, e_traffic, 1);
    if (t != NULL) {
        t->hidden = E_ARENA_NEW(arena, uint8_t, p->vehicles->cfg->capacity);
    }
    if (t == NULL || t->hidden == NULL) {
        e_arena_reset_to(arena, mark);
        return 0;
    }
    t->ops = &e_traffic_module_ops;
    t->cfg = cfg;
    p->ai->traffic = t;
    e_traffic_reset(e);
    return 1;
}
