/*
 * e_vehicle.c - vehicles (e_vehicle.h): the pool, an arcade bicycle model in
 * fixed point, collisions with the world, with actors and with other vehicles,
 * running over, entering, leaving and stealing, and the drawing.
 *
 * One step (e_vehicle_step):
 *   1. USE: the driver gets out; the vehicle goes on with a zero intent. dt is
 *      clamped to E_VEHICLE_DT_MAX.
 *   2. Steering eases towards intent.turn.
 *   3. Speed: drag, then throttle, brake, reverse or coasting.
 *   4. Yaw from the speed (bicycle model, no slip); none in the air.
 *   5. World: the motion in sub-steps against the probes, then gravity.
 *   6. Actors run over or pushed aside, then the other vehicles.
 *   7. The driver's body follows the vehicle.
 */
#include "e_vehicle_internal.h"
#include "e_memory.h"
#include "e_play_math.h"

#include <string.h>

/* Probes of the outline: 3 on the axis, 4 corners, and 2 more on the axis of a
 * vehicle longer than 3 * probe_half. */
#define E_VEH_NPROBES 9

E_STATIC_ASSERT(E_VEHICLE_SUBSTEP * 4 <= E_CELL_SIZE, substeps_never_skip_a_cell);
E_STATIC_ASSERT((E_VEHICLE_MAX_SUBSTEPS & (E_VEHICLE_MAX_SUBSTEPS - 1)) == 0,
                substeps_are_a_power_of_two);

/* The vehicle module, or NULL when e_vehicles_init was not called. */
static e_vehicles *e_veh_module(e_engine *e)
{
    return e_engine_play(e)->vehicles;
}

/* The vehicle's own frame for a heading: forward (f) and right (r), unit
 * vectors in X/Z. */
typedef struct e_veh_frame {
    e_fx fx, fz, rx, rz;
} e_veh_frame;

static e_veh_frame e_veh_frame_of(e_angle heading)
{
    e_veh_frame k;
    e_fx s = e_sin(heading), c = e_cos(heading);
    k.fx = -s;      /* e_yaw_forward */
    k.fz = -c;
    k.rx = c;       /* forward turned a quarter clockwise */
    k.rz = -s;
    return k;
}

/* A point of the vehicle's frame (lr to the right, lf forward) in the world. */
static void e_veh_to_world(const e_veh_frame *k, e_fx cx, e_fx cz, e_fx lr, e_fx lf, e_fx *x,
                           e_fx *z)
{
    *x = cx + e_fxmul(k->rx, lr) + e_fxmul(k->fx, lf);
    *z = cz + e_fxmul(k->rz, lr) + e_fxmul(k->fz, lf);
}

/* A world offset (dx, dz) in the vehicle's frame. */
static void e_veh_to_local(const e_veh_frame *k, e_fx dx, e_fx dz, e_fx *lr, e_fx *lf)
{
    *lr = e_fxmul(k->rx, dx) + e_fxmul(k->rz, dz);
    *lf = e_fxmul(k->fx, dx) + e_fxmul(k->fz, dz);
}

/* ------------------------------------------------------------------------- */
/* World probes                                                              */
/* ------------------------------------------------------------------------- */

/*
 * Probes a vehicle of type t at (x, z) facing `heading` with its floor at y:
 * returns the mask of blocked probes (bit i = probe i) and stores in *floor the
 * highest floor of the free probes (y when every probe is blocked).
 */
static unsigned e_veh_probe(const e_world *w, const e_vehicle_type *t, e_fx x, e_fx z,
                            e_angle heading, e_fx y, e_fx *floor)
{
    /* The centres of the probes in the vehicle's frame, and their
     * half-widths. */
    const e_fx ofs = t->half_l - t->probe_half;     /* along the axis */
    const e_fx cr = t->half_w - E_VEHICLE_CORNER_HALF;
    const e_fx cf = t->half_l - E_VEHICLE_CORNER_HALF;
    const e_fx lr[E_VEH_NPROBES] = { 0, 0, 0, cr, -cr, cr, -cr, 0, 0 };
    const e_fx lf[E_VEH_NPROBES] = { 0, ofs, -ofs, cf, cf, -cf, -cf, ofs / 2, -ofs / 2 };
    const unsigned n = ofs > 2 * t->probe_half ? E_VEH_NPROBES : E_VEH_NPROBES - 2;
    e_veh_frame k = e_veh_frame_of(heading);
    e_fx top = y + E_STEP_MAX, best = E_FX_MIN;
    unsigned mask = 0, i;

    for (i = 0; i < n; i++) {
        e_fx px, pz, f;
        e_veh_to_world(&k, x, z, lr[i], lf[i], &px, &pz);
        f = e_world_floor_under(w, px, pz,
                                (i < 3 || i >= 7) ? t->probe_half : E_VEHICLE_CORNER_HALF);
        if (f > top) {
            mask |= 1u << i;
        } else if (f > best) {
            best = f;
        }
    }
    *floor = best == E_FX_MIN ? y : best;
    return mask;
}

/* The moving state of one step: the pose and the mask of blocked probes in
 * it. */
typedef struct e_veh_move {
    const e_world *w;
    const e_vehicle_type *t;
    e_vehicle *v;
    unsigned   mask;
} e_veh_move;

/* The mask of the current pose. */
static unsigned e_veh_current(const e_veh_move *m, e_fx *floor)
{
    const e_vehicle *v = m->v;
    return e_veh_probe(m->w, m->t, v->body.x, v->body.z, v->heading, v->body.y, floor);
}

/* Moves the vehicle to the pose (x, z, heading) when it blocks no new probe.
 * Returns 1 when moved. */
static int e_veh_try(e_veh_move *m, e_fx x, e_fx z, e_angle heading)
{
    e_fx floor;
    unsigned mask = e_veh_probe(m->w, m->t, x, z, heading, m->v->body.y, &floor);
    if (mask & ~m->mask) {
        return 0;
    }
    m->v->body.x = x;
    m->v->body.z = z;
    m->v->heading = heading;
    m->mask = mask;
    return 1;
}

/* Moves the vehicle by (dx, dz) (one axis is 0), or as far as possible when
 * that is blocked (bisected, flush to d / 2^E_VEHICLE_BISECT). Returns 1 on a
 * hit. */
static int e_veh_slide(e_veh_move *m, e_fx dx, e_fx dz)
{
    e_vehicle *v = m->v;
    int i;
    if (e_veh_try(m, v->body.x + dx, v->body.z + dz, v->heading)) {
        return 0;
    }
    for (i = 0; i < E_VEHICLE_BISECT; i++) {
        dx /= 2;
        dz /= 2;
        e_veh_try(m, v->body.x + dx, v->body.z + dz, v->heading);
    }
    return 1;
}

/* Steps the vehicle up onto the highest free floor under it. */
static void e_veh_step_up(e_veh_move *m)
{
    e_vehicle *v = m->v;
    e_fx floor;
    e_veh_current(m, &floor);
    if (floor > v->body.y) {
        v->body.y = floor;
        if (v->body.vy < 0) {
            v->body.vy = 0;
        }
        v->body.on_ground = 1;
        /* Higher up, fewer probes are blocked. */
        m->mask = e_veh_current(m, &floor);
    }
}

/* Gravity, landing, and sticking to a floor up to E_STEP_MAX below (down a
 * ramp), as e_world_move_box. */
static void e_veh_gravity(e_veh_move *m, e_fx dt)
{
    e_vehicle *v = m->v;
    e_fx floor, y0 = v->body.y;
    e_veh_current(m, &floor);
    v->body.vy -= e_fxmul(E_GRAVITY, dt);
    v->body.y += e_fxmul(v->body.vy, dt);
    if (v->body.y <= floor) {
        v->body.y = floor;
        v->body.vy = 0;
        v->body.on_ground = 1;
    } else if (v->body.on_ground && v->body.vy <= 0 && floor >= y0 - E_STEP_MAX) {
        v->body.y = floor;
        v->body.vy = 0;
    } else {
        v->body.on_ground = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Physics                                                                   */
/* ------------------------------------------------------------------------- */

/* New speed for the throttle `move` (e_vehicle.h, "Physics"). */
static e_fx e_veh_speed(const e_vehicle_type *t, e_fx s, e_fx move, int on_ground, e_fx dt)
{
    e_fx drag = e_fxmul(e_fxmul(t->drag, e_fxmul(s, e_fxabs(s))), dt);
    /* Drag first, so that the throttle can still reach the exact top speed. */
    s = s > 0 ? e_fxmax(s - drag, 0) : e_fxmin(s - drag, 0);
    if (!on_ground) {
        return s;
    }
    if (move > 0) {
        e_fx want = e_fxmul(move, t->max_speed);
        if (s < 0) {
            s = e_fxmin(s + e_fxmul(e_fxmul(t->brake, move), dt), 0);
        } else if (s < want) {
            s = e_fxmin(s + e_fxmul(t->accel, dt), want);
        } else {
            s = e_play_approach(s, want, e_fxmul(t->roll, dt));
        }
    } else if (move < 0) {
        e_fx want = e_fxmul(move, t->max_reverse);   /* negative */
        if (s > 0) {
            s = e_fxmax(s + e_fxmul(e_fxmul(t->brake, move), dt), 0);
        } else if (s > want) {
            s = e_fxmax(s - e_fxmul(t->rev_accel, dt), want);
        } else {
            s = e_play_approach(s, want, e_fxmul(t->roll, dt));
        }
    } else {
        s = e_play_approach(s, 0, e_fxmul(t->roll, dt));
    }
    return s;
}

/* Yaw of this step, in angle units. */
static int32_t e_veh_yaw(const e_vehicle_type *t, const e_vehicle *v, e_fx dt)
{
    int32_t rate = (int32_t)(((int64_t)v->speed * t->yaw_per_mps) >> E_FX_SHIFT);
    if (!v->body.on_ground) {
        return 0;
    }
    rate = e_fxclamp(rate, -t->yaw_rate_max, t->yaw_rate_max);
    return e_fxmul(v->steer, e_play_angle_step(rate, dt));
}

/* Speed after a wall contact on one axis; `keep` is the heading component on
 * the free axis. A new contact keeps the projection of the velocity on the
 * free axis (speed * keep^2); while the contact lasts the speed is capped at
 * max_speed * keep^2, so the vehicle slides along the wall at full throttle
 * but never builds up speed against it. */
static e_fx e_veh_wall_speed(const e_vehicle_type *t, const e_vehicle *v, e_fx keep)
{
    e_fx k2 = e_fxmul(keep, keep);
    e_fx s = v->speed, cap = e_fxmul(t->max_speed, k2);
    if (!(v->flags & E_VEHICLE_CONTACT)) {
        s = e_fxmul(s, k2);
    }
    return e_fxclamp(s, -cap, cap);
}

/* Step 5: the motion against the world, in sub-steps. */
static void e_veh_move_world(const e_world *w, const e_vehicle_type *t, e_vehicle *v,
                             int32_t yaw, e_fx dt)
{
    e_veh_move m;
    e_fx dist = e_fxmul(v->speed, dt), floor, keep = 0;
    int shift = 0, n, i, hit_x = 0, hit_z = 0;
    int32_t yaw_sub;

    m.w = w;
    m.t = t;
    m.v = v;
    m.mask = e_veh_current(&m, &floor);

    while ((1 << shift) < E_VEHICLE_MAX_SUBSTEPS &&
           (e_fxabs(dist) >> shift) > E_VEHICLE_SUBSTEP) {
        shift++;
    }
    n = 1 << shift;
    dist /= n;
    yaw_sub = yaw / n;

    for (i = 0; i < n; i++) {
        e_veh_frame k;
        int32_t dh = i == 0 ? yaw - yaw_sub * (n - 1) : yaw_sub;
        if (dh != 0) {
            /* Blocked: it keeps its heading against the wall. */
            e_veh_try(&m, v->body.x, v->body.z, (e_angle)(v->heading + (e_angle)dh));
        }
        /* A blocked axis stops for the rest of the step. */
        k = e_veh_frame_of(v->heading);
        if (!hit_x && e_veh_slide(&m, e_fxmul(k.fx, dist), 0)) {
            hit_x = 1;
            keep = k.fz;
        }
        if (!hit_z && e_veh_slide(&m, 0, e_fxmul(k.fz, dist))) {
            hit_z = 1;
            keep = k.fx;
        }
        e_veh_step_up(&m);
    }
    if (hit_x && hit_z) {
        v->speed = 0;
    } else if (hit_x || hit_z) {
        v->speed = e_veh_wall_speed(t, v, keep);
    }
    if (hit_x || hit_z) {
        v->flags = (uint8_t)(v->flags | E_VEHICLE_CONTACT);
    } else {
        v->flags = (uint8_t)(v->flags & ~E_VEHICLE_CONTACT);
    }
    e_veh_gravity(&m, dt);
}

/* ------------------------------------------------------------------------- */
/* Actors and other vehicles                                                 */
/* ------------------------------------------------------------------------- */

/* 1 when the point (x, z) is within `margin` of the outline of vehicle v of
 * type t. Stores the point in the vehicle's frame in *lr, *lf when they are not
 * NULL. */
static int e_veh_inside(const e_vehicle_type *t, const e_vehicle *v, e_fx x, e_fx z, e_fx margin,
                        e_fx *lr, e_fx *lf)
{
    e_veh_frame k = e_veh_frame_of(v->heading);
    e_fx r, f;
    e_veh_to_local(&k, x - v->body.x, z - v->body.z, &r, &f);
    if (lr != NULL) {
        *lr = r;
        *lf = f;
    }
    return e_fxabs(r) < t->half_w + margin && e_fxabs(f) < t->half_l + margin;
}

int e_veh__crush(e_engine *e, const e_vehicle *v, const e_veh_pose *before, int i,
                 const e_actor *a)
{
    const e_vehicle_type *t = e_play__vehicle_type(e_veh_module(e), v);
    e_veh_frame k0;
    e_fx lr0, lf0, impact, away;
    e_vec3 af;
    int dir;

    if (v->speed == 0) {
        return 0;
    }
    /* Only the end the vehicle drives towards hits, and only an actor that was
     * beyond that end before the motion. */
    k0 = e_veh_frame_of(before->heading);
    e_veh_to_local(&k0, a->body.x - before->x, a->body.z - before->z, &lr0, &lf0);
    dir = v->speed > 0 ? 1 : -1;
    if ((dir > 0 ? lf0 : -lf0) < t->half_l + a->body.half_w ||
        e_fxabs(lr0) >= t->half_w + a->body.half_w) {
        return 0;
    }
    /* The actor's own speed away from the vehicle softens the hit. */
    af = e_yaw_forward(a->heading);
    away = e_fxmul(a->speed, e_fxmul(af.x, k0.fx) + e_fxmul(af.z, k0.fz)) * dir;
    impact = e_fxabs(v->speed) - e_fxmax(away, 0);
    if (impact < t->crush_speed) {
        return 0;
    }
    if (impact >= t->crush_kill_speed) {
        e_actor_kill(e, i, v->driver);
    } else {
        (void)e_actor_damage(e, i, (int)(((int64_t)impact * t->crush_damage) >> E_FX_SHIFT),
                             v->driver);
    }
    e_play__emit(e, E_PLAY_VEHICLE_HIT, i, v->driver, e_vehicle_index(e, v), impact);
    return 1;
}

/* The actors are pushed sideways out of the vehicle (shoved aside, not carried
 * along), or along it when a wall stops the sideways push, their own walls
 * through e_world_move_box. Corpses are not pushed: the vehicle drives over
 * them. */
void e_veh__push_actors(e_engine *e, const e_vehicle *v, const e_veh_pose *before)
{
    const e_play *p = e_engine_play(e);
    const e_world *w = e_engine_world(e);
    const e_vehicle_type *t = e_play__vehicle_type(p->vehicles, v);
    e_veh_frame k = e_veh_frame_of(v->heading);
    int i, n = e_play__nactors(p);
    for (i = 0; i < n; i++) {
        e_actor *a = &p->actors->items[i];
        e_fx lr, lf, d, margin;
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE | E_ACTOR_DEAD)) != E_ACTOR_ACTIVE ||
            a->body.y >= v->body.y + t->height || a->body.y + a->body.height <= v->body.y) {
            continue;
        }
        margin = a->body.half_w;
        if (!e_veh_inside(t, v, a->body.x, a->body.z, margin, &lr, &lf)) {
            continue;
        }
        if (e_veh__crush(e, v, before, i, a) && !e_actor_alive(a)) {
            continue;   /* the body lies where it was hit */
        }
        d = (lr >= 0 ? t->half_w + margin - lr : -(t->half_w + margin) - lr);
        e_world_move_box(w, &a->body, e_fxmul(k.rx, d), e_fxmul(k.rz, d), 0);
        if (e_veh_inside(t, v, a->body.x, a->body.z, margin, &lr, &lf)) {
            d = (lf >= 0 ? t->half_l + margin - lf : -(t->half_l + margin) - lf);
            e_world_move_box(w, &a->body, e_fxmul(k.fx, d), e_fxmul(k.fz, d), 0);
        }
    }
}

/* Pushes vehicle v out of the other vehicles (three or five circles each) and bounces it
 * back when it was driving into one. The other one is not moved: it resolves its
 * own contacts in its own step. */
static void e_veh_push_vehicles(const e_world *w, const e_vehicles *mod,
                                const e_vehicle_type *t, e_vehicle *v)
{
    /* The circles: radius = half width, at the centre and reaching the front and
     * the back, and halfway to them when they would leave a gap (a long vehicle). */
    const e_fx cv = t->half_l - t->half_w;
    const e_fx ofs[5] = { 0, cv, -cv, cv / 2, -cv / 2 };
    const int na = cv > 2 * t->half_w ? 5 : 3;
    int j;
    for (j = 0; j < mod->cfg->capacity; j++) {
        const e_vehicle *o = &mod->items[j];
        const e_vehicle_type *ot;
        e_fx dmin, reach, co;
        int64_t dmin2;
        e_veh_frame kv, ko;
        int a, b, nb, bounced = 0;
        if (o == v || !(o->flags & E_VEHICLE_ACTIVE)) {
            continue;
        }
        ot = e_play__vehicle_type(mod, o);
        dmin = t->half_w + ot->half_w;
        reach = t->half_l + ot->half_l + dmin;
        if (e_fxabs(o->body.x - v->body.x) > reach || e_fxabs(o->body.z - v->body.z) > reach ||
            o->body.y - v->body.y >= t->height || v->body.y - o->body.y >= ot->height) {
            continue;
        }
        dmin2 = (int64_t)dmin * dmin;
        co = ot->half_l - ot->half_w;
        nb = co > 2 * ot->half_w ? 5 : 3;
        ko = e_veh_frame_of(o->heading);
        for (a = 0; a < na; a++) {
            for (b = 0; b < nb; b++) {
                static const int8_t part[5] = { 0, 2, -2, 1, -1 };
                e_fx ax, az, bx, bz, dx, dz, d, pen, nx, nz;
                int64_t d2;
                e_veh_move m;
                e_fx floor;
                kv = e_veh_frame_of(v->heading);
                e_veh_to_world(&kv, v->body.x, v->body.z, 0, ofs[a], &ax, &az);
                e_veh_to_world(&ko, o->body.x, o->body.z, 0, part[b] * (co / 2) +
                               (part[b] == 2 ? co % 2 : part[b] == -2 ? -(co % 2) : 0),
                               &bx, &bz);
                dx = ax - bx;
                dz = az - bz;
                d2 = (int64_t)dx * dx + (int64_t)dz * dz;
                if (d2 >= dmin2) {
                    continue;
                }
                d = (e_fx)e_isqrt64((uint64_t)d2);
                if (d == 0) {
                    nx = -kv.fx;     /* same spot: back off along the heading */
                    nz = -kv.fz;
                } else {
                    nx = e_fxdiv(dx, d);
                    nz = e_fxdiv(dz, d);
                }
                pen = dmin - d;
                m.w = w;
                m.t = t;
                m.v = v;
                m.mask = e_veh_current(&m, &floor);
                e_veh_try(&m, v->body.x + e_fxmul(nx, pen), v->body.z + e_fxmul(nz, pen),
                          v->heading);
                /* Driving into it (velocity against the normal): bounce. */
                if (!bounced &&
                    e_fxmul(v->speed, e_fxmul(kv.fx, nx) + e_fxmul(kv.fz, nz)) < 0) {
                    v->speed = -e_fxmul(v->speed, t->bounce);
                    bounced = 1;
                }
            }
        }
    }
}

/* Keeps the driver's body at the vehicle. */
static void e_veh_sync_driver(e_engine *e, const e_vehicle *v)
{
    e_actor *d = e_actor_get(e, v->driver);
    if (d == NULL) {
        return;
    }
    d->body.x = v->body.x;
    d->body.y = v->body.y;
    d->body.z = v->body.z;
    d->body.vy = 0;
    d->body.on_ground = v->body.on_ground;
    d->heading = v->heading;
    d->speed = 0;
}

/* ------------------------------------------------------------------------- */
/* Pool                                                                      */
/* ------------------------------------------------------------------------- */

static void e_veh_clear(e_vehicle *v)
{
    memset(v, 0, sizeof(*v));
    v->driver = -1;
    v->brain.lane = E_LANE_NONE;
    v->brain.next_lane = E_LANE_NONE;
}

void e_vehicles_reset(e_engine *e)
{
    e_vehicles *m = e_veh_module(e);
    int i;
    for (i = 0; i < e_vehicle_capacity(e); i++) {
        e_veh_clear(&m->items[i]);
    }
}

e_vehicle *e_vehicle_get(e_engine *e, int index)
{
    e_vehicles *m = e_veh_module(e);
    if (m == NULL || index < 0 || index >= m->cfg->capacity) {
        return NULL;
    }
    return &m->items[index];
}

int e_vehicle_index(e_engine *e, const e_vehicle *v)
{
    const e_vehicles *m = e_veh_module(e);
    E_ASSERT(m != NULL && v >= m->items && v < m->items + m->cfg->capacity);
    return (int)(v - m->items);
}

int e_vehicle_count(e_engine *e)
{
    const e_vehicles *m = e_veh_module(e);
    int i, n = 0;
    for (i = 0; i < e_vehicle_capacity(e); i++) {
        n += (m->items[i].flags & E_VEHICLE_ACTIVE) != 0;
    }
    return n;
}

int e_vehicle_capacity(e_engine *e)
{
    return e_play__nvehicles(e_engine_play(e));
}

const e_vehicle_type *e_vehicle_type_of(e_engine *e, const e_vehicle *v)
{
    const e_vehicles *m = e_veh_module(e);
    E_ASSERT(m != NULL && v->type < m->cfg->ntypes);
    return e_play__vehicle_type(m, v);
}

unsigned e_vehicle_blocked(e_engine *e, const e_vehicle *v)
{
    e_fx floor;
    return e_veh_probe(e_engine_world(e), e_vehicle_type_of(e, v), v->body.x, v->body.z,
                       v->heading, v->body.y, &floor);
}

int e_vehicle_spawn(e_engine *e, int type, e_fx x, e_fx z, e_angle heading, uint8_t flags)
{
    const e_world *w = e_engine_world(e);
    e_vehicles *m = e_veh_module(e);
    int i;
    if (m == NULL || type < 0 || type >= m->cfg->ntypes) {
        return -1;
    }
    for (i = 0; i < m->cfg->capacity; i++) {
        e_vehicle *v = &m->items[i];
        const e_vehicle_type *t = &m->cfg->types[type];
        e_fx floor;
        if (v->flags & E_VEHICLE_ACTIVE) {
            continue;
        }
        e_veh_clear(v);
        v->flags = (uint8_t)(flags | E_VEHICLE_ACTIVE);
        v->type = (uint8_t)type;
        v->prefab = t->prefab;
        v->heading = heading;
        v->body.x = x;
        v->body.z = z;
        v->body.half_w = t->half_w;
        v->body.height = t->height;
        /* On the highest floor under it that is not a wall, as seen from the
         * ground at its centre. */
        e_veh_probe(w, t, x, z, heading, e_world_height_at(w, x, z), &floor);
        v->body.y = floor;
        v->body.on_ground = 1;
        e_play__emit(e, E_PLAY_VEHICLE_SPAWNED, -1, -1, i, 0);
        return i;
    }
    return -1;
}

int e_vehicle_remove(e_engine *e, int index)
{
    e_vehicle *v = e_vehicle_get(e, index);
    const e_actor *d;
    if (v == NULL || !(v->flags & E_VEHICLE_ACTIVE)) {
        return 0;
    }
    d = e_actor_get(e, v->driver);
    if (d != NULL) {
        if (e_actor_can_despawn(d)) {
            e_actor_remove(e, v->driver);   /* also empties the seat */
        } else {
            e_vehicle_exit(e, index);
        }
    }
    e_play__emit(e, E_PLAY_VEHICLE_REMOVING, -1, -1, index, 0);
    e_veh_clear(v);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Driving                                                                   */
/* ------------------------------------------------------------------------- */

void e_vehicle_step(e_engine *e, e_vehicle *v, const e_intent *in, e_fx dt)
{
    static const e_intent none = { 0, 0, 0, 0 };
    const e_world *w = e_engine_world(e);
    const e_vehicle_type *t;
    e_veh_pose before;
    e_fx turn;

    if (!(v->flags & E_VEHICLE_ACTIVE)) {
        return;
    }
    if (v->flags & E_VEHICLE_SUNK) {
        return;
    }
    t = e_vehicle_type_of(e, v);
    if ((in->buttons & E_INTENT_USE) && v->driver >= 0) {
        e_vehicle_exit(e, e_vehicle_index(e, v));
        in = &none;
    }
    dt = e_fxclamp(dt, 0, E_VEHICLE_DT_MAX);

    turn = e_fxclamp(in->turn, -E_FX_ONE, E_FX_ONE);
    v->steer = e_play_approach(v->steer, turn, e_fxmul(t->steer_rate, dt));
    v->speed = e_veh_speed(t, v->speed, e_fxclamp(in->move, -E_FX_ONE, E_FX_ONE),
                           v->body.on_ground, dt);

    before.x = v->body.x;
    before.z = v->body.z;
    before.heading = v->heading;
    e_veh_move_world(w, t, v, e_veh_yaw(t, v, dt), dt);
    e_veh__push_actors(e, v, &before);
    e_veh_push_vehicles(w, e_veh_module(e), t, v);
    e_veh_sync_driver(e, v);
    if (v->body.on_ground && e_world_in_water(w, v->body.x, v->body.y, v->body.z)) {
        /* Sunk: stopped for good, the driver drowns (thrown out beside it). */
        v->flags = (uint8_t)(v->flags | E_VEHICLE_SUNK);
        v->speed = 0;
        v->steer = 0;
        if (v->driver >= 0) {
            e_actor_drown(e, v->driver);
        }
    }
}

void e_vehicles_update(e_engine *e, e_fx dt, int frozen)
{
    static const e_intent none = { 0, 0, 0, 0 };
    e_vehicles *m = e_veh_module(e);
    const e_actors *actors = e_engine_play(e)->actors;
    int i;
    for (i = 0; i < e_vehicle_capacity(e); i++) {
        e_vehicle *v = &m->items[i];
        e_actor *driver;
        if (!(v->flags & E_VEHICLE_ACTIVE)) {
            continue;
        }
        driver = e_actor_get(e, v->driver);
        if (driver == NULL) {
            e_vehicle_step(e, v, &none, dt);
        } else if (v->driver != frozen) {
            e_vehicle_step(e, v, &driver->intent, dt);
            driver->intent.buttons = (uint16_t)(driver->intent.buttons &
                ~(E_INTENT_ONESHOT | (unsigned)actors->cfg->oneshot));
        }
    }
}

/* Marks the vehicle the player drives as the "last driven" one (persistent), and
 * gives the previous one back to the spawner. */
static void e_veh_mark_last_driven(e_vehicles *m, e_vehicle *v)
{
    int i;
    for (i = 0; i < m->cfg->capacity; i++) {
        e_vehicle *o = &m->items[i];
        if (o != v && (o->flags & E_VEHICLE_LAST_DRIVEN)) {
            o->flags = (uint8_t)(o->flags & ~(E_VEHICLE_LAST_DRIVEN | E_VEHICLE_PERSISTENT));
        }
    }
    if (!(v->flags & E_VEHICLE_PERSISTENT)) {
        v->flags = (uint8_t)(v->flags | E_VEHICLE_PERSISTENT | E_VEHICLE_LAST_DRIVEN);
    }
}

int e_vehicle_try_enter(e_engine *e, int actor)
{
    e_vehicles *m = e_veh_module(e);
    e_actor *a = e_actor_get(e, actor);
    e_vehicle *best = NULL;
    int64_t best_d2 = 0;
    int i;

    if (m == NULL || a == NULL ||
        (a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE | E_ACTOR_DEAD)) != E_ACTOR_ACTIVE) {
        return -1;
    }
    for (i = 0; i < m->cfg->capacity; i++) {
        e_vehicle *v = &m->items[i];
        const e_vehicle_type *t;
        const e_actor *d;
        e_fx lr, lf, ox, oz;
        int64_t d2;
        if ((v->flags & (E_VEHICLE_ACTIVE | E_VEHICLE_SUNK)) != E_VEHICLE_ACTIVE) {
            continue;
        }
        t = e_play__vehicle_type(m, v);
        if (e_fxabs(a->body.y - v->body.y) > t->enter_dy ||
            !e_veh_inside(t, v, a->body.x, a->body.z, t->enter_dist, &lr, &lf)) {
            continue;
        }
        d = e_actor_get(e, v->driver);
        if (d != NULL && d->ctrl == E_CTRL_PLAYER) {
            continue;       /* the player's vehicle is never taken */
        }
        /* Distance to the outline (0 inside). */
        ox = e_fxmax(e_fxabs(lr) - t->half_w, 0);
        oz = e_fxmax(e_fxabs(lf) - t->half_l, 0);
        d2 = (int64_t)ox * ox + (int64_t)oz * oz;
        if (d2 > (int64_t)t->enter_dist * t->enter_dist) {
            continue;
        }
        if (best == NULL || d2 < best_d2) {
            best = v;
            best_d2 = d2;
        }
    }
    if (best == NULL) {
        return -1;
    }
    i = (int)(best - m->items);
    if (best->driver >= 0) {
        /* The driver is pulled out and goes back to its own controller, on
         * foot, with a zero intent (its brain decides again). */
        e_actor *d = e_actor_get(e, best->driver);
        e_vehicle_exit(e, i);
        if (d->ctrl != E_CTRL_PLAYER) {
            d->ctrl = d->default_ctrl;
        }
        memset(&d->intent, 0, sizeof(d->intent));
    }
    a->flags = (uint8_t)(a->flags | E_ACTOR_IN_VEHICLE);
    a->vehicle = (int8_t)i;
    best->driver = (int8_t)actor;
    if (a->ctrl == E_CTRL_PLAYER) {
        e_veh_mark_last_driven(m, best);
    }
    e_veh_sync_driver(e, best);
    e_play__emit(e, E_PLAY_VEHICLE_ENTERED, actor, -1, i, 0);
    return i;
}

/* 1 when actor d can stand at (x, z) next to vehicle v: no wall (a floor at most
 * E_STEP_MAX above the vehicle's) and no other vehicle there. */
static int e_veh_spot_free(const e_world *w, const e_vehicles *m, const e_vehicle *v,
                           const e_actor *d, e_fx x, e_fx z)
{
    int j;
    if (e_world_floor_under(w, x, z, d->body.half_w) > v->body.y + E_STEP_MAX) {
        return 0;
    }
    for (j = 0; j < m->cfg->capacity; j++) {
        const e_vehicle *o = &m->items[j];
        if (o != v && (o->flags & E_VEHICLE_ACTIVE) &&
            e_veh_inside(e_play__vehicle_type(m, o), o, x, z, d->body.half_w, NULL, NULL)) {
            return 0;
        }
    }
    return 1;
}

void e_vehicle_exit(e_engine *e, int index)
{
    const e_world *w;
    e_vehicle *v = e_vehicle_get(e, index);
    const e_vehicles *m = e_veh_module(e);
    const e_vehicle_type *t;
    e_actor *d;
    e_veh_frame k;
    e_fx side, end, x, z;
    int actor, i;

    if (v == NULL || !(v->flags & E_VEHICLE_ACTIVE)) {
        return;
    }
    actor = v->driver;
    d = e_actor_get(e, actor);
    if (d == NULL) {
        return;
    }
    w = e_engine_world(e);
    t = e_play__vehicle_type(m, v);
    k = e_veh_frame_of(v->heading);
    side = t->half_w + d->body.half_w + t->exit_gap;
    end = t->half_l + d->body.half_w + t->exit_gap;
    /* Last resort, every spot blocked: the vehicle's centre (it never overlaps a
     * wall; its next step pushes the actor out of it). */
    x = v->body.x;
    z = v->body.z;
    for (i = 0; i < 4; i++) {
        /* Candidate spots in the vehicle's frame: the driver's door (left), the
         * other door, behind, in front. */
        const e_fx spot_r[4] = { -side, side, 0, 0 };
        const e_fx spot_f[4] = { t->door_ahead, t->door_ahead, -end, end };
        e_fx sx, sz;
        e_veh_to_world(&k, v->body.x, v->body.z, spot_r[i], spot_f[i], &sx, &sz);
        if (e_veh_spot_free(w, m, v, d, sx, sz)) {
            x = sx;
            z = sz;
            break;
        }
    }
    d->flags = (uint8_t)(d->flags & ~E_ACTOR_IN_VEHICLE);
    d->vehicle = -1;
    v->driver = -1;
    e_actor_place(e, d, x, z, v->heading);
    e_play__emit(e, E_PLAY_VEHICLE_LEFT, actor, -1, index, 0);
}

void e_vehicles_draw(e_engine *e)
{
    const e_vehicles *m = e_veh_module(e);
    int i;
    for (i = 0; i < e_vehicle_capacity(e); i++) {
        const e_vehicle *v = &m->items[i];
        if (v->flags & E_VEHICLE_ACTIVE) {
            e_draw_prefab(e, v->prefab, e_v3(v->body.x, v->body.y, v->body.z), v->heading);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Module                                                                    */
/* ------------------------------------------------------------------------- */

/* The seats follow the actors: a removed one leaves its vehicle empty. */
static void e_veh_react(e_engine *e, const e_play_event *ev)
{
    e_vehicle *v;
    if (ev->kind != E_PLAY_ACTOR_REMOVING) {
        return;
    }
    v = e_vehicle_get(e, ev->vehicle);
    if (v != NULL && v->driver == ev->actor) {
        v->driver = -1;
    }
}

static const e_vehicle_ops e_veh_ops = {
    e_veh_react, e_vehicles_reset, e_vehicles_update, e_vehicles_draw, e_vehicle_try_enter,
    e_vehicle_exit, e_vehicle_spawn, e_vehicle_remove
};

/* The limits of e_vehicle_type that the physics rely on. */
static int e_veh_type_ok(const e_vehicle_type *t)
{
    const int64_t reach = (int64_t)E_VEHICLE_MAX_SUBSTEPS * E_VEHICLE_SUBSTEP * E_FX_ONE;
    return t->half_w > 0 && t->half_l >= t->half_w && t->height > 0 &&
           t->probe_half > E_VEHICLE_CORNER_HALF && t->probe_half <= t->half_w &&
           (int64_t)t->half_l <= (int64_t)5 * t->probe_half && t->max_speed > 0 &&
           t->max_reverse > 0 && (int64_t)t->max_speed * E_VEHICLE_DT_MAX <= reach &&
           (int64_t)t->max_reverse * E_VEHICLE_DT_MAX <= reach;
}

int e_vehicles_init(e_engine *e, const e_vehicles_config *cfg)
{
    e_play *p = e_engine_play(e);
    e_arena *arena = e_mem_persistent();
    e_vehicles *m;
    size_t mark;
    int i;

    if (cfg == NULL || p->actors == NULL || p->vehicles != NULL || e_mem_is_sealed() ||
        cfg->types == NULL || cfg->ntypes == 0 || cfg->capacity == 0 ||
        cfg->capacity > E_MAX_VEHICLES ||
        !e_play__pools_ok(cfg->pools, cfg->npools, cfg->ntypes)) {
        return 0;
    }
    for (i = 0; i < cfg->ntypes; i++) {
        if (!e_veh_type_ok(&cfg->types[i])) {
            return 0;
        }
    }
    mark = e_arena_mark(arena);
    m = E_ARENA_NEW(arena, e_vehicles, 1);
    if (m != NULL) {
        m->items = E_ARENA_NEW(arena, e_vehicle, cfg->capacity);
    }
    if (m == NULL || m->items == NULL) {
        e_arena_reset_to(arena, mark);
        return 0;
    }
    m->ops = &e_veh_ops;
    m->cfg = cfg;
    p->vehicles = m;
    e_vehicles_reset(e);
    return 1;
}
