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

/*
 * The path of a driver, three straight segments: k[0] -> k[1] -> k[2] -> k[3].
 * For a left or right turn, k[1] = k[2] is the elbow where the lines of lane a
 * and lane b cross, so that the pursuit of a point ahead draws a round turn
 * inside the junction; otherwise (straight on, U-turn) k[1] is the end of a,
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

/* The speed limit an obstacle ahead of the vehicle sets (a vehicle or an actor
 * on foot in a corridor along its heading), or `limit`. */
static e_fx e_traffic_obstacles(e_engine *e, const e_vehicle *v, e_fx limit)
{
    const e_play *p = e_engine_play(e);
    const e_traffic_config *cfg = p->ai->traffic->cfg;
    const e_vehicle_type *t = e_play__vehicle_type(p->vehicles, v);
    e_vec3 f = e_yaw_forward(v->heading);
    int i;
    for (i = 0; i < e_play__nvehicles(p); i++) {
        const e_vehicle *o = &p->vehicles->items[i];
        const e_vehicle_type *ot;
        e_fx rx, rz, ahead, side;
        if (o == v || !(o->flags & E_VEHICLE_ACTIVE)) {
            continue;
        }
        ot = e_play__vehicle_type(p->vehicles, o);
        rx = o->body.x - v->body.x;
        rz = o->body.z - v->body.z;
        ahead = e_fxmul(rx, f.x) + e_fxmul(rz, f.z);
        side = e_fxabs(e_fxmul(rx, f.z) - e_fxmul(rz, f.x));
        if (ahead > 0 && ahead < E_FX(22) &&
            side < t->half_w + ot->half_w + E_FX_FRAC(1, 5)) {
            e_fx gap = ahead - t->half_l - ot->half_l - cfg->gap;
            limit = e_fxmin(limit, e_fxmax(e_fxmul(gap, E_FX_FRAC(4, 5)), 0));
        }
    }
    for (i = 0; i < e_play__nactors(p); i++) {
        const e_actor *a = &p->actors->items[i];
        e_fx rx, rz, ahead, side;
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE)) != E_ACTOR_ACTIVE) {
            continue;
        }
        rx = a->body.x - v->body.x;
        rz = a->body.z - v->body.z;
        ahead = e_fxmul(rx, f.x) + e_fxmul(rz, f.z);
        side = e_fxabs(e_fxmul(rx, f.z) - e_fxmul(rz, f.x));
        if (ahead > 0 && ahead < E_FX(16) && side < t->half_w + E_FX_FRAC(3, 5)) {
            e_fx gap = ahead - t->half_l - a->body.half_w - cfg->walker_gap;
            limit = e_fxmin(limit, e_fxmax(e_fxmul(gap, E_FX_FRAC(4, 5)), 0));
        }
    }
    return limit;
}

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
    e_fx s, look, tx, tz, want, limit;
    int32_t err;
    e_road_turn_kind turn;

    if (ai == NULL || ai->traffic == NULL) {
        return;
    }
    cfg = ai->traffic->cfg;
    t = e_vehicle_type_of(e, v);

    /* The actor's own brain restarts when it gets out. */
    memset(&driver->brain, 0, sizeof(driver->brain));

    if (br->mode == E_AI_DRIVE_NEW || br->mode == E_AI_DRIVE_LOST || br->lane == E_LANE_NONE ||
        (int)br->lane >= e_road_lane_count(d)) {
        e_fx along = 0;
        int lane = e_road_nearest_lane(d, v->body.x, v->body.y, v->body.z, v->heading, cfg->lane_search,
                                       &along);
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
    }
    if (br->next_lane == E_LANE_NONE) {
        br->next_lane = (uint16_t)e_road_next_lane(d, br->lane, e_ai__rand(ai));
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
        br->next_lane = (uint16_t)e_road_next_lane(d, br->lane, e_ai__rand(ai));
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
            br->next_lane = (uint16_t)e_road_next_lane(d, br->lane, e_ai__rand(ai));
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
    if (br->mode == E_AI_DRIVE_LANE &&
        e_fxabs(e_fxmul(v->body.x - path.a.x0, path.a.dz) -
                e_fxmul(v->body.z - path.a.z0, path.a.dx)) > E_FX(6)) {
        br->mode = E_AI_DRIVE_LOST;
    }

    /* Steering towards the look-ahead point. */
    look = cfg->look + e_fxmul(e_fxmax(v->speed, 0), E_FX_HALF);
    e_traffic_path_point(&path, s + look, &tx, &tz);
    err = (int16_t)(e_angle)(e_ai__yaw_of(tx - v->body.x, tz - v->body.z) - v->heading);

    /* Speed: cruise, slower for a turn ahead and across the node, and for what
     * is in front. */
    want = cfg->cruise_speed;
    turn = e_road_turn(d, br->lane, br->next_lane);
    if (turn != E_ROAD_STRAIGHT) {
        e_fx slow = turn == E_ROAD_UTURN ? cfg->uturn_speed : cfg->turn_speed;
        e_fx left = br->mode == E_AI_DRIVE_NODE ? 0 : e_fxmax(path.a.length - s, 0);
        want = e_fxmin(want, slow + e_fxmul(left, E_FX_FRAC(3, 5)));
    }
    if (err > E_ANGLE_DEG(30) || err < -E_ANGLE_DEG(30)) {
        want = e_fxmin(want, cfg->turn_speed);
    }
    limit = e_traffic_obstacles(e, v, want);

    memset(it, 0, sizeof(*it));
    it->turn = e_fxclamp((e_fx)(((int64_t)err * E_FX_ONE) / E_ANGLE_DEG(30)), -E_FX_ONE,
                         E_FX_ONE);
    if (limit < E_FX(1)) {
        it->move = e_traffic_stop_move(v);
    } else {
        it->move = e_traffic_speed_move(t, v, limit);
    }

    /* Stuck: wants to go, does not move. */
    if (limit > E_FX(2) && v->speed < E_FX_HALF) {
        if (++br->arg >= E_AI_STUCK_THINKS) {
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
        hidden = e_ai__hidden(ai, view, v->body.x, v->body.y, v->body.z, E_FX(3));
        if (e_ai__hidden_too_long(&hidden_runs[i], hidden, ai->cfg->hidden_limit) ||
            e_ai__too_far(ai, view, v->body.x, v->body.z)) {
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
static void e_traffic_spawn_vehicle(e_engine *e, const e_view *view)
{
    struct e_ai *ai = e_ai__module(e);
    const e_traffic_config *cfg = ai->traffic->cfg;
    const e_world *w = e_engine_world(e);
    const e_game_data *d = w->data;
    int lanes = e_road_lane_count(d), t;
    if (lanes <= 0) {
        return;
    }
    for (t = 0; t < ai->cfg->spawn_tries; t++) {
        int lane = (int)e_ai__rand_below(ai, (uint32_t)lanes);
        e_fx len = e_road_lane_length(d, lane), along, x, z;
        e_angle heading;
        int vi, ci;
        e_vehicle *v;
        if (len < E_FX(8)) {
            continue;
        }
        along = E_FX(3) + (e_fx)e_ai__rand_below(ai, (uint32_t)(len - E_FX(6)));
        e_road_lane_point(d, lane, along, &x, &z, &heading);
        if (!e_ai__spawn_place(ai, w, view, x, z, E_FX(3)) ||
            !e_ai__place_free(e, x, z, E_FX(4), E_FX(12))) {
            continue;
        }
        vi = e_vehicle_spawn(e, e_ai__pick(ai, cfg->vehicle_types, cfg->nvehicle_types), x, z,
                             heading, 0);
        if (vi < 0) {
            return;
        }
        ci = e_actor_spawn(e, e_ai__pick(ai, cfg->driver_types, cfg->ndriver_types), x, z,
                           heading, E_CTRL_AI, 0);
        if (ci < 0) {
            e_vehicle_remove(e, vi);
            return;
        }
        if (e_vehicle_try_enter(e, ci) != vi) {
            const e_actor *a = e_actor_get(e, ci);
            if (a->flags & E_ACTOR_IN_VEHICLE) {
                e_vehicle_exit(e, a->vehicle);
            }
            e_actor_remove(e, ci);
            e_vehicle_remove(e, vi);
            return;
        }
        v = e_vehicle_get(e, vi);
        v->brain.lane = (uint16_t)lane;
        v->brain.next_lane = E_LANE_NONE;
        v->brain.along = along;
        v->brain.mode = E_AI_DRIVE_LANE;
        v->brain.arg = 0;
        ai->traffic->spawned = 1;
        return;
    }
}

static int e_traffic_spawn(e_engine *e, const e_view *view, const e_ai_census *c)
{
    const struct e_ai *ai = e_ai__module(e);
    const e_traffic_config *cfg = ai->traffic->cfg;
    if (c->vehicles >= cfg->vehicles || c->free_vehicles <= cfg->free_vehicles ||
        c->free_actors <= ai->cfg->free_actors) {
        return 0;
    }
    e_traffic_spawn_vehicle(e, view);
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
    e_traffic_reset, e_traffic_despawn, e_traffic_count, e_traffic_spawn, e_traffic_clear,
    e_traffic_think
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
