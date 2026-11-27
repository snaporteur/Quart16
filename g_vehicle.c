/*
 * g_vehicle.c - cars (task T13): the pool, an arcade bicycle model in fixed
 * point, collisions with the cell grid, with characters and with other cars,
 * entering, leaving and stealing a car, and the drawing.
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation.
 * File-local names use the g_veh_ prefix (see game.h). The constants and the
 * units are in g_vehicle.h ("Physics").
 *
 * ---------------------------------------------------------------------------
 * One step (g_vehicle_step)
 * ---------------------------------------------------------------------------
 *   1. USE: the driver gets out (g_vehicle_exit); the car goes on with a zero
 *      intent. dt is clamped to G_VEH_DT_MAX.
 *   2. Steering eases linearly towards intent.turn at G_VEH_STEER_RATE.
 *   3. Speed (on the ground only; in the air only the drag acts):
 *        drag:   speed -= G_VEH_DRAG * speed * |speed| * dt (never past 0);
 *        move>0: brake while rolling backwards, else accelerate at
 *                G_VEH_ACCEL up to move * G_VEH_MAX_SPEED (above it: coast);
 *        move<0: brake at G_VEH_BRAKE * |move| while rolling forwards, else
 *                reverse at G_VEH_REV_ACCEL down to move * G_VEH_MAX_REVERSE;
 *        move=0: coast, G_VEH_ROLL towards 0.
 *   4. Yaw (bicycle model, no slip): yaw rate = speed / G_VEH_TURN_RADIUS,
 *      capped at G_VEH_YAW_RATE_MAX, times steer. It is proportional to the
 *      signed speed: no turning in place, and reversing turns the other way
 *      like a real car. No yaw in the air.
 *   5. Grid. The motion (yaw and the move along the heading) is split into
 *      1, 2, 4 or 8 equal sub-steps of at most G_VEH_SUBSTEP (0.5 m, a
 *      quarter of a cell), so no wall is ever skipped. In each sub-step:
 *        - the heading turns, unless the turned car is blocked (it keeps its
 *          heading against the wall);
 *        - then it moves along X, then along Z. An axis whose move is blocked
 *          is bisected (3 halvings: flush to ~4 cm), then stops for the rest
 *          of the step;
 *        - the car steps up onto the highest floor under it (kerbs, ramps).
 *      After a contact on one axis the speed keeps its projection on the
 *      other one, speed *= f_other^2 (f = the unit heading), on the first
 *      frame of the contact, and is capped at G_VEH_MAX_SPEED * f_other^2
 *      while it lasts (G_VEH_CONTACT): a head-on hit stops the car, a grazing
 *      one slides along the wall and loses little speed, and the loss does
 *      not depend on the frame rate. Blocked on both axes: speed 0.
 *      Then gravity, landing and sticking down a ramp, as e_world_move_box.
 *   6. Living characters on foot inside the car's outline are run over when
 *      the front or back hit them fast enough (crushing, g_vehicle.h), else
 *      pushed aside (sideways, out of the box); corpses are left where they
 *      lie. Then other cars: three circles per car,
 *      this car is pushed back out of the other, and bounces back at a
 *      quarter of its speed if it was driving into it.
 *   7. The driver's body follows the car.
 *
 * ---------------------------------------------------------------------------
 * The car against the grid
 * ---------------------------------------------------------------------------
 * The engine only collides square boxes (e_world_move_box), and a car is a
 * 1.8 x 4.2 m rectangle that turns. So the car is probed with 7 samples in
 * its own frame (r = right, f = forward), each a square footprint passed to
 * e_world_floor_under:
 *   - 3 boxes of half-width G_VEH_PROBE_HALF (0.8 m) on its axis, at 0 and
 *     +-G_VEH_PROBE_OFS (1.3 m): together they span the length exactly;
 *   - its 4 corners, as tiny boxes (1/16 m).
 * A sample is blocked when its floor is higher than the car's y plus
 * E_STEP_MAX (a wall, a high kerb, the map border). A pose is allowed when it
 * blocks no sample that was not already blocked in the current pose, so a car
 * that starts in a wall (spawned or pushed there) can still drive away from
 * it. The car's floor is the highest floor of its free samples.
 * Cost: 7 e_world_floor_under per probe, up to ~6 probes per sub-step.
 */
#include "game.h"
#include "data.h"

#include <string.h>

/* The car prefab exists from assets version 3 (task T12). */
#define G_VEH_PREFAB DATA_PREFAB_CAR

/* Probes (see above). */
#define G_VEH_PROBE_HALF   E_FX_FRAC(4, 5)
#define G_VEH_PROBE_OFS    (G_VEH_HALF_L - G_VEH_PROBE_HALF)   /* 1.3 m */
#define G_VEH_CORNER_HALF  E_FX_FRAC(1, 16)
#define G_VEH_NPROBES      7

/* Halvings of a blocked axis move. */
#define G_VEH_BISECT       3

/* Circles of a car against other cars: radius = half width, at 0 and +-1.2 m
 * along the axis (they reach the front and the back). */
#define G_VEH_CIRCLE_OFS   (G_VEH_HALF_L - G_VEH_HALF_W)

/* Exit spot: this far from the side of the car, this far ahead of its
 * centre (the driver's door). */
#define G_VEH_EXIT_GAP     E_FX_FRAC(1, 5)
#define G_VEH_DOOR_OFS     E_FX_FRAC(2, 5)

/* A character can get in when its feet are within this height of the car. */
#define G_VEH_ENTER_DY     E_FX_FRAC(3, 2)

E_STATIC_ASSERT(G_VEH_SUBSTEP * 4 <= E_CELL_SIZE, substeps_never_skip_a_cell);
E_STATIC_ASSERT((int64_t)G_VEH_MAX_SPEED * G_VEH_DT_MAX <= (int64_t)8 * G_VEH_SUBSTEP * E_FX_ONE,
                eight_substeps_cover_the_top_speed);

static g_vehicle g_veh_pool[G_MAX_VEHICLES];

/* The car's own frame for a heading: forward (f) and right (r), unit vectors
 * in X/Z. */
typedef struct g_veh_frame {
    e_fx fx, fz, rx, rz;
} g_veh_frame;

static g_veh_frame g_veh_frame_of(e_angle heading)
{
    g_veh_frame k;
    e_fx s = e_sin(heading), c = e_cos(heading);
    k.fx = -s;      /* e_yaw_forward */
    k.fz = -c;
    k.rx = c;       /* forward turned a quarter clockwise */
    k.rz = -s;
    return k;
}

/* A point of the car's frame (lr to the right, lf forward) in the world. */
static void g_veh_to_world(const g_veh_frame *k, e_fx cx, e_fx cz, e_fx lr, e_fx lf, e_fx *x,
                           e_fx *z)
{
    *x = cx + e_fxmul(k->rx, lr) + e_fxmul(k->fx, lf);
    *z = cz + e_fxmul(k->rz, lr) + e_fxmul(k->fz, lf);
}

/* A world offset (dx, dz) in the car's frame. */
static void g_veh_to_local(const g_veh_frame *k, e_fx dx, e_fx dz, e_fx *lr, e_fx *lf)
{
    *lr = e_fxmul(k->rx, dx) + e_fxmul(k->rz, dz);
    *lf = e_fxmul(k->fx, dx) + e_fxmul(k->fz, dz);
}

/* ------------------------------------------------------------------------- */
/* Grid probes                                                               */
/* ------------------------------------------------------------------------- */

/*
 * Probes the car at (x, z) facing `heading` with its floor at y: returns the
 * mask of blocked samples (bit i = sample i) and stores in *floor the highest
 * floor of the free samples (y when every sample is blocked).
 */
static unsigned g_veh_probe(const e_world *w, e_fx x, e_fx z, e_angle heading, e_fx y,
                            e_fx *floor)
{
    static const e_fx lr[G_VEH_NPROBES] = {
        0, 0, 0,
        G_VEH_HALF_W - G_VEH_CORNER_HALF, -(G_VEH_HALF_W - G_VEH_CORNER_HALF),
        G_VEH_HALF_W - G_VEH_CORNER_HALF, -(G_VEH_HALF_W - G_VEH_CORNER_HALF)
    };
    static const e_fx lf[G_VEH_NPROBES] = {
        0, G_VEH_PROBE_OFS, -G_VEH_PROBE_OFS,
        G_VEH_HALF_L - G_VEH_CORNER_HALF, G_VEH_HALF_L - G_VEH_CORNER_HALF,
        -(G_VEH_HALF_L - G_VEH_CORNER_HALF), -(G_VEH_HALF_L - G_VEH_CORNER_HALF)
    };
    static const e_fx half[G_VEH_NPROBES] = {
        G_VEH_PROBE_HALF, G_VEH_PROBE_HALF, G_VEH_PROBE_HALF,
        G_VEH_CORNER_HALF, G_VEH_CORNER_HALF, G_VEH_CORNER_HALF, G_VEH_CORNER_HALF
    };
    g_veh_frame k = g_veh_frame_of(heading);
    e_fx top = y + E_STEP_MAX, best = E_FX_MIN;
    unsigned mask = 0, i;

    for (i = 0; i < G_VEH_NPROBES; i++) {
        e_fx px, pz, f;
        g_veh_to_world(&k, x, z, lr[i], lf[i], &px, &pz);
        f = e_world_floor_under(w, px, pz, half[i]);
        if (f > top) {
            mask |= 1u << i;
        } else if (f > best) {
            best = f;
        }
    }
    *floor = best == E_FX_MIN ? y : best;
    return mask;
}

/* The moving state of one step: the pose and the mask of blocked samples in
 * it. */
typedef struct g_veh_move {
    const e_world *w;
    g_vehicle *v;
    unsigned   mask;
} g_veh_move;

/* Moves the car to the pose (x, z, heading) when it blocks no new sample.
 * Returns 1 when moved. */
static int g_veh_try(g_veh_move *m, e_fx x, e_fx z, e_angle heading)
{
    e_fx floor;
    unsigned mask = g_veh_probe(m->w, x, z, heading, m->v->body.y, &floor);
    if (mask & ~m->mask) {
        return 0;
    }
    m->v->body.x = x;
    m->v->body.z = z;
    m->v->heading = heading;
    m->mask = mask;
    return 1;
}

/* Moves the car by (dx, dz) (one axis is 0), or as far as possible when that
 * is blocked (bisected, flush to d / 2^G_VEH_BISECT). Returns 1 on a hit. */
static int g_veh_slide(g_veh_move *m, e_fx dx, e_fx dz)
{
    g_vehicle *v = m->v;
    int i;
    if (g_veh_try(m, v->body.x + dx, v->body.z + dz, v->heading)) {
        return 0;
    }
    for (i = 0; i < G_VEH_BISECT; i++) {
        dx /= 2;
        dz /= 2;
        g_veh_try(m, v->body.x + dx, v->body.z + dz, v->heading);
    }
    return 1;
}

/* Steps the car up onto the highest free floor under it. */
static void g_veh_step_up(g_veh_move *m)
{
    g_vehicle *v = m->v;
    e_fx floor;
    g_veh_probe(m->w, v->body.x, v->body.z, v->heading, v->body.y, &floor);
    if (floor > v->body.y) {
        v->body.y = floor;
        if (v->body.vy < 0) {
            v->body.vy = 0;
        }
        v->body.on_ground = 1;
        /* Higher up, fewer samples are blocked. */
        m->mask = g_veh_probe(m->w, v->body.x, v->body.z, v->heading, v->body.y, &floor);
    }
}

/* Gravity, landing, and sticking to a floor up to E_STEP_MAX below (down a
 * ramp), as e_world_move_box. */
static void g_veh_gravity(g_veh_move *m, e_fx dt)
{
    g_vehicle *v = m->v;
    e_fx floor, y0 = v->body.y;
    g_veh_probe(m->w, v->body.x, v->body.z, v->heading, y0, &floor);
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

/* v moved towards `to` by at most `step` (>= 0). */
static e_fx g_veh_approach(e_fx v, e_fx to, e_fx step)
{
    if (v < to) {
        return e_fxmin(v + step, to);
    }
    return e_fxmax(v - step, to);
}

/* New speed for the throttle `move` (see step 3 above). */
static e_fx g_veh_speed(e_fx s, e_fx move, int on_ground, e_fx dt)
{
    e_fx drag = e_fxmul(e_fxmul(G_VEH_DRAG, e_fxmul(s, e_fxabs(s))), dt);
    /* Drag first, so that the throttle can still reach the exact top speed. */
    s = s > 0 ? e_fxmax(s - drag, 0) : e_fxmin(s - drag, 0);
    if (!on_ground) {
        return s;
    }
    if (move > 0) {
        e_fx want = e_fxmul(move, G_VEH_MAX_SPEED);
        if (s < 0) {
            s = e_fxmin(s + e_fxmul(e_fxmul(G_VEH_BRAKE, move), dt), 0);
        } else if (s < want) {
            s = e_fxmin(s + e_fxmul(G_VEH_ACCEL, dt), want);
        } else {
            s = g_veh_approach(s, want, e_fxmul(G_VEH_ROLL, dt));
        }
    } else if (move < 0) {
        e_fx want = e_fxmul(move, G_VEH_MAX_REVERSE);   /* negative */
        if (s > 0) {
            s = e_fxmax(s + e_fxmul(e_fxmul(G_VEH_BRAKE, move), dt), 0);
        } else if (s > want) {
            s = e_fxmax(s - e_fxmul(G_VEH_REV_ACCEL, dt), want);
        } else {
            s = g_veh_approach(s, want, e_fxmul(G_VEH_ROLL, dt));
        }
    } else {
        s = g_veh_approach(s, 0, e_fxmul(G_VEH_ROLL, dt));
    }
    return s;
}

/* Yaw of this step, in angle units (step 4 above). */
static int32_t g_veh_yaw(const g_vehicle *v, e_fx dt)
{
    int32_t rate = (int32_t)(((int64_t)v->speed * G_VEH_YAW_PER_MPS) >> E_FX_SHIFT);
    if (!v->body.on_ground) {
        return 0;
    }
    rate = g_clamp(rate, -G_VEH_YAW_RATE_MAX, G_VEH_YAW_RATE_MAX);
    return e_fxmul(v->steer, g_angle_step(rate, dt));
}

/* Speed after a wall contact on one axis; `keep` is the heading component on
 * the free axis. A new contact keeps the projection of the velocity on the
 * free axis (speed * keep^2); while the contact lasts the speed is capped at
 * G_VEH_MAX_SPEED * keep^2, so the car slides along the wall at full
 * throttle but never builds up speed against it. */
static e_fx g_veh_wall_speed(const g_vehicle *v, e_fx keep)
{
    e_fx k2 = e_fxmul(keep, keep);
    e_fx s = v->speed, cap = e_fxmul(G_VEH_MAX_SPEED, k2);
    if (!(v->flags & G_VEH_CONTACT)) {
        s = e_fxmul(s, k2);
    }
    return g_clamp(s, -cap, cap);
}

/* Step 5: the motion against the grid, in sub-steps. */
static void g_veh_move_grid(const e_world *w, g_vehicle *v, int32_t yaw, e_fx dt)
{
    g_veh_move m;
    e_fx dist = e_fxmul(v->speed, dt), floor, keep = 0;
    int shift = 0, n, i, hit_x = 0, hit_z = 0;
    int32_t yaw_sub;

    m.w = w;
    m.v = v;
    m.mask = g_veh_probe(w, v->body.x, v->body.z, v->heading, v->body.y, &floor);

    while (shift < 3 && (e_fxabs(dist) >> shift) > G_VEH_SUBSTEP) {
        shift++;
    }
    n = 1 << shift;
    dist /= n;
    yaw_sub = yaw / n;

    for (i = 0; i < n; i++) {
        g_veh_frame k;
        int32_t dh = i == 0 ? yaw - yaw_sub * (n - 1) : yaw_sub;
        if (dh != 0) {
            /* Blocked: it keeps its heading against the wall. */
            g_veh_try(&m, v->body.x, v->body.z, (e_angle)(v->heading + (e_angle)dh));
        }
        /* A blocked axis stops for the rest of the step. */
        k = g_veh_frame_of(v->heading);
        if (!hit_x && g_veh_slide(&m, e_fxmul(k.fx, dist), 0)) {
            hit_x = 1;
            keep = k.fz;
        }
        if (!hit_z && g_veh_slide(&m, 0, e_fxmul(k.fz, dist))) {
            hit_z = 1;
            keep = k.fx;
        }
        g_veh_step_up(&m);
    }
    if (hit_x && hit_z) {
        v->speed = 0;
    } else if (hit_x || hit_z) {
        v->speed = g_veh_wall_speed(v, keep);
    }
    if (hit_x || hit_z) {
        v->flags = (uint8_t)(v->flags | G_VEH_CONTACT);
    } else {
        v->flags = (uint8_t)(v->flags & ~G_VEH_CONTACT);
    }
    g_veh_gravity(&m, dt);
}

/* ------------------------------------------------------------------------- */
/* Characters and other cars                                                 */
/* ------------------------------------------------------------------------- */

/* 1 when the vertical extents of a car and a character overlap. */
static int g_veh_overlaps_y(const g_vehicle *v, const g_character *ch)
{
    return ch->body.y < v->body.y + G_VEH_HEIGHT && ch->body.y + G_CHAR_HEIGHT > v->body.y;
}

/* 1 when the point (x, z) is within `margin` of the outline of car v. Stores
 * the point in the car's frame in *lr, *lf when they are not NULL. */
static int g_veh_inside(const g_vehicle *v, e_fx x, e_fx z, e_fx margin, e_fx *lr, e_fx *lf)
{
    g_veh_frame k = g_veh_frame_of(v->heading);
    e_fx r, f;
    g_veh_to_local(&k, x - v->body.x, z - v->body.z, &r, &f);
    if (lr != NULL) {
        *lr = r;
        *lf = f;
    }
    return e_fxabs(r) < G_VEH_HALF_W + margin && e_fxabs(f) < G_VEH_HALF_L + margin;
}

/* The car's pose before this step's motion (for the crush test). */
typedef struct g_veh_pose {
    e_fx    x, z;
    e_angle heading;
} g_veh_pose;

/*
 * Crushing (g_vehicle.h): character `i`, alive and on foot, is inside car v
 * after its motion. Returns 1 when the front or the back hit it (it then
 * took damage, or died), 0 otherwise. `before` is the car's pose before the
 * motion.
 */
static int g_veh_crush(e_engine *e, const g_vehicle *v, const g_veh_pose *before, int i,
                       const g_character *ch)
{
    g_veh_frame k0;
    e_fx lr0, lf0, impact, away;
    e_vec3 cf;
    int dir;

    if (v->speed == 0) {
        return 0;
    }
    /* Only the end the car drives towards hits, and only a character that
     * was beyond that end before the motion. */
    k0 = g_veh_frame_of(before->heading);
    g_veh_to_local(&k0, ch->body.x - before->x, ch->body.z - before->z, &lr0, &lf0);
    dir = v->speed > 0 ? 1 : -1;
    if ((dir > 0 ? lf0 : -lf0) < G_VEH_HALF_L + G_CHAR_HALF_W ||
        e_fxabs(lr0) >= G_VEH_HALF_W + G_CHAR_HALF_W) {
        return 0;
    }
    /* The character's own speed away from the car softens the hit. */
    cf = e_yaw_forward(ch->heading);
    away = e_fxmul(ch->speed, e_fxmul(cf.x, k0.fx) + e_fxmul(cf.z, k0.fz)) * dir;
    impact = e_fxabs(v->speed) - e_fxmax(away, 0);
    if (impact < G_VEH_CRUSH_SPEED) {
        return 0;
    }
    if (impact >= G_VEH_CRUSH_KILL_SPEED) {
        g_character_kill(e, i, v->driver);
    } else if (!g_character_damage(e, i, (int)(((int64_t)impact * G_VEH_CRUSH_DAMAGE) >>
                                               E_FX_SHIFT),
                                   v->driver)) {
        g_ai_alert(e, ch->body.x, ch->body.z, G_AI_CRASH_ALARM_RADIUS);
    }
    return 1;
}

/* Living characters on foot inside the car: run over when hit hard enough
 * (g_veh_crush), else pushed out of it, sideways (GTA style: they are
 * shoved aside, not carried along), or along the car when a wall stops the
 * sideways push. Their own walls through e_world_move_box. Corpses are not
 * pushed: the car drives over them. */
static void g_veh_push_characters(e_engine *e, const g_vehicle *v, const g_veh_pose *before)
{
    const e_world *w = e_engine_world(e);
    const e_fx margin = G_CHAR_HALF_W;
    g_veh_frame k = g_veh_frame_of(v->heading);
    int i;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_character *ch = g_character_get(i);
        e_fx lr, lf, d;
        if ((ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE | G_CHAR_DEAD)) != G_CHAR_ACTIVE ||
            !g_veh_overlaps_y(v, ch) ||
            !g_veh_inside(v, ch->body.x, ch->body.z, margin, &lr, &lf)) {
            continue;
        }
        if (g_veh_crush(e, v, before, i, ch) && !g_character_alive(ch)) {
            continue;   /* the body lies where it was hit */
        }
        d = (lr >= 0 ? G_VEH_HALF_W + margin - lr : -(G_VEH_HALF_W + margin) - lr);
        e_world_move_box(w, &ch->body, e_fxmul(k.rx, d), e_fxmul(k.rz, d), 0);
        if (g_veh_inside(v, ch->body.x, ch->body.z, margin, &lr, &lf)) {
            d = (lf >= 0 ? G_VEH_HALF_L + margin - lf : -(G_VEH_HALF_L + margin) - lf);
            e_world_move_box(w, &ch->body, e_fxmul(k.fx, d), e_fxmul(k.fz, d), 0);
        }
    }
}

/* Pushes car v out of the other cars (three circles each) and bounces it back
 * when it was driving into one. The other car is not moved: it resolves its
 * own contacts in its own step. */
static void g_veh_push_cars(const e_world *w, g_vehicle *v)
{
    static const e_fx ofs[3] = { 0, G_VEH_CIRCLE_OFS, -G_VEH_CIRCLE_OFS };
    const e_fx dmin = 2 * G_VEH_HALF_W;
    const int64_t dmin2 = (int64_t)dmin * dmin;
    int j;
    for (j = 0; j < G_MAX_VEHICLES; j++) {
        const g_vehicle *o = &g_veh_pool[j];
        g_veh_frame kv, ko;
        int a, b, bounced = 0;
        if (o == v || !(o->flags & G_VEH_ACTIVE) ||
            e_fxabs(o->body.x - v->body.x) > 2 * G_VEH_HALF_L + dmin ||
            e_fxabs(o->body.z - v->body.z) > 2 * G_VEH_HALF_L + dmin ||
            e_fxabs(o->body.y - v->body.y) >= G_VEH_HEIGHT) {
            continue;
        }
        ko = g_veh_frame_of(o->heading);
        for (a = 0; a < 3; a++) {
            for (b = 0; b < 3; b++) {
                e_fx ax, az, bx, bz, dx, dz, d, pen, nx, nz;
                int64_t d2;
                g_veh_move m;
                e_fx floor;
                kv = g_veh_frame_of(v->heading);
                g_veh_to_world(&kv, v->body.x, v->body.z, 0, ofs[a], &ax, &az);
                g_veh_to_world(&ko, o->body.x, o->body.z, 0, ofs[b], &bx, &bz);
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
                m.v = v;
                m.mask = g_veh_probe(w, v->body.x, v->body.z, v->heading, v->body.y, &floor);
                g_veh_try(&m, v->body.x + e_fxmul(nx, pen), v->body.z + e_fxmul(nz, pen),
                          v->heading);
                /* Driving into it (velocity against the normal): bounce. */
                if (!bounced &&
                    e_fxmul(v->speed, e_fxmul(kv.fx, nx) + e_fxmul(kv.fz, nz)) < 0) {
                    v->speed = -e_fxmul(v->speed, G_VEH_BOUNCE);
                    bounced = 1;
                }
            }
        }
    }
}

/* Keeps the driver's body at the car. */
static void g_veh_sync_driver(g_vehicle *v)
{
    g_character *d = g_character_get(v->driver);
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

static void g_veh_clear(g_vehicle *v)
{
    memset(v, 0, sizeof(*v));
    v->driver = -1;
    v->brain.lane = G_LANE_NONE;
    v->brain.next_lane = G_LANE_NONE;
}

void g_vehicles_reset(void)
{
    int i;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        g_veh_clear(&g_veh_pool[i]);
    }
}

int g_vehicle_spawn(e_engine *e, e_fx x, e_fx z, e_angle heading, uint8_t flags)
{
    const e_world *w = e_engine_world(e);
    int i;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        g_vehicle *v = &g_veh_pool[i];
        e_fx floor;
        if (v->flags & G_VEH_ACTIVE) {
            continue;
        }
        g_veh_clear(v);
        v->flags = (uint8_t)(flags | G_VEH_ACTIVE);
        v->prefab = G_VEH_PREFAB;
        v->heading = heading;
        v->body.x = x;
        v->body.z = z;
        v->body.half_w = G_VEH_HALF_W;
        v->body.height = G_VEH_HEIGHT;
        /* On the highest floor under it that is not a wall, as seen from the
         * ground at its centre. */
        g_veh_probe(w, x, z, heading, e_world_height_at(w, x, z), &floor);
        v->body.y = floor;
        v->body.on_ground = 1;
        return i;
    }
    return -1;
}

int g_vehicle_remove(e_engine *e, int index)
{
    g_vehicle *v = g_vehicle_get(index);
    g_character *d;
    if (v == NULL || !(v->flags & G_VEH_ACTIVE)) {
        return 0;
    }
    d = g_character_get(v->driver);
    if (d != NULL) {
        if (g_character_can_despawn(d)) {
            g_character_remove(v->driver);   /* also clears v->driver */
        } else {
            g_vehicle_exit(e, index);
        }
    }
    g_veh_clear(v);
    return 1;
}

g_vehicle *g_vehicle_get(int index)
{
    if (index < 0 || index >= G_MAX_VEHICLES) {
        return NULL;
    }
    return &g_veh_pool[index];
}

int g_vehicle_count(void)
{
    int i, n = 0;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        n += (g_veh_pool[i].flags & G_VEH_ACTIVE) != 0;
    }
    return n;
}

/* ------------------------------------------------------------------------- */
/* Driving                                                                   */
/* ------------------------------------------------------------------------- */

void g_vehicle_step(e_engine *e, g_vehicle *v, const g_intent *in, e_fx dt)
{
    static const g_intent none = { 0, 0, 0, { 0, 0, 0 } };
    const e_world *w = e_engine_world(e);
    g_veh_pose before;
    e_fx turn;

    if (!(v->flags & G_VEH_ACTIVE)) {
        return;
    }
    if ((in->buttons & G_INTENT_USE) && v->driver >= 0) {
        g_vehicle_exit(e, (int)(v - g_veh_pool));
        in = &none;
    }
    dt = g_clamp(dt, 0, G_VEH_DT_MAX);

    turn = g_clamp(in->turn, -E_FX_ONE, E_FX_ONE);
    v->steer = g_veh_approach(v->steer, turn, e_fxmul(G_VEH_STEER_RATE, dt));
    v->speed = g_veh_speed(v->speed, g_clamp(in->move, -E_FX_ONE, E_FX_ONE),
                           v->body.on_ground, dt);

    before.x = v->body.x;
    before.z = v->body.z;
    before.heading = v->heading;
    g_veh_move_grid(w, v, g_veh_yaw(v, dt), dt);
    g_veh_push_characters(e, v, &before);
    g_veh_push_cars(w, v);
    g_veh_sync_driver(v);
}

/* Marks the car the player drives as the "last driven" one (persistent),
 * and gives the previous one back to the spawner. */
static void g_veh_mark_last_driven(g_vehicle *v)
{
    int i;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        g_vehicle *o = &g_veh_pool[i];
        if (o != v && (o->flags & G_VEH_LAST_DRIVEN)) {
            o->flags = (uint8_t)(o->flags & ~(G_VEH_LAST_DRIVEN | G_VEH_PERSISTENT));
        }
    }
    if (!(v->flags & G_VEH_PERSISTENT)) {
        v->flags = (uint8_t)(v->flags | G_VEH_PERSISTENT | G_VEH_LAST_DRIVEN);
    }
}

int g_vehicle_try_enter(e_engine *e, int ch_index)
{
    g_character *ch = g_character_get(ch_index);
    g_vehicle *best = NULL;
    int64_t best_d2 = 0;
    int i;

    if (ch == NULL ||
        (ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE | G_CHAR_DEAD)) != G_CHAR_ACTIVE) {
        return -1;
    }
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        g_vehicle *v = &g_veh_pool[i];
        const g_character *d;
        e_fx lr, lf, ox, oz;
        int64_t d2;
        if (!(v->flags & G_VEH_ACTIVE) ||
            e_fxabs(ch->body.y - v->body.y) > G_VEH_ENTER_DY ||
            !g_veh_inside(v, ch->body.x, ch->body.z, G_VEH_ENTER_DIST, &lr, &lf)) {
            continue;
        }
        d = g_character_get(v->driver);
        if (d != NULL && d->ctrl == G_CTRL_PLAYER) {
            continue;       /* the player's car is never taken */
        }
        /* Distance to the outline (0 inside). */
        ox = e_fxmax(e_fxabs(lr) - G_VEH_HALF_W, 0);
        oz = e_fxmax(e_fxabs(lf) - G_VEH_HALF_L, 0);
        d2 = (int64_t)ox * ox + (int64_t)oz * oz;
        if (d2 > (int64_t)G_VEH_ENTER_DIST * G_VEH_ENTER_DIST) {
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
    i = (int)(best - g_veh_pool);
    if (best->driver >= 0) {
        /* GTA style: the AI driver is pulled out and goes back to its own
         * controller, on foot, with a zero intent (its brain decides again). */
        g_character *d = g_character_get(best->driver);
        g_vehicle_exit(e, i);
        if (d->ctrl != G_CTRL_PLAYER) {
            d->ctrl = d->default_ctrl;
        }
        memset(&d->intent, 0, sizeof(d->intent));
    }
    ch->flags = (uint8_t)(ch->flags | G_CHAR_IN_VEHICLE);
    ch->vehicle = (int8_t)i;
    best->driver = (int8_t)ch_index;
    if (ch->ctrl == G_CTRL_PLAYER) {
        g_veh_mark_last_driven(best);
    }
    g_veh_sync_driver(best);
    return i;
}

/* 1 when a character can stand at (x, z) next to car v: no wall (a floor at
 * most E_STEP_MAX above the car's) and no other car there. */
static int g_veh_spot_free(const e_world *w, const g_vehicle *v, e_fx x, e_fx z)
{
    int j;
    if (e_world_floor_under(w, x, z, G_CHAR_HALF_W) > v->body.y + E_STEP_MAX) {
        return 0;
    }
    for (j = 0; j < G_MAX_VEHICLES; j++) {
        const g_vehicle *o = &g_veh_pool[j];
        if (o != v && (o->flags & G_VEH_ACTIVE) &&
            g_veh_inside(o, x, z, G_CHAR_HALF_W, NULL, NULL)) {
            return 0;
        }
    }
    return 1;
}

void g_vehicle_exit(e_engine *e, int v_index)
{
    const e_world *w;
    g_vehicle *v = g_vehicle_get(v_index);
    g_character *d;
    g_veh_frame k;
    /* Candidate spots in the car's frame: the driver's door (left), the other
     * door, behind, in front. */
    const e_fx side = G_VEH_HALF_W + G_CHAR_HALF_W + G_VEH_EXIT_GAP;
    const e_fx end = G_VEH_HALF_L + G_CHAR_HALF_W + G_VEH_EXIT_GAP;
    const e_fx spot_r[4] = { -side, side, 0, 0 };
    const e_fx spot_f[4] = { G_VEH_DOOR_OFS, G_VEH_DOOR_OFS, -end, end };
    e_fx x, z;
    int i;

    if (v == NULL || !(v->flags & G_VEH_ACTIVE)) {
        return;
    }
    d = g_character_get(v->driver);
    if (d == NULL) {
        return;
    }
    w = e_engine_world(e);
    k = g_veh_frame_of(v->heading);
    /* Last resort, every spot blocked: the car's centre (the car never
     * overlaps a wall; its next step pushes the character out of it). */
    x = v->body.x;
    z = v->body.z;
    for (i = 0; i < 4; i++) {
        e_fx sx, sz;
        g_veh_to_world(&k, v->body.x, v->body.z, spot_r[i], spot_f[i], &sx, &sz);
        if (g_veh_spot_free(w, v, sx, sz)) {
            x = sx;
            z = sz;
            break;
        }
    }
    d->flags = (uint8_t)(d->flags & ~G_CHAR_IN_VEHICLE);
    d->vehicle = -1;
    v->driver = -1;
    g_character_place(e, d, x, z, v->heading);
}

void g_vehicle_draw(e_engine *e)
{
    int i;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        const g_vehicle *v = &g_veh_pool[i];
        if (v->flags & G_VEH_ACTIVE) {
            e_draw_prefab(e, v->prefab, e_v3(v->body.x, v->body.y, v->body.z), v->heading);
        }
    }
}
