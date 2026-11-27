/*
 * game.c - gameplay (task T8): the player box, tank controls, gravity and
 * stairs through e_world_move_box, and a GTA III-like third-person camera.
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation.
 * The controls are listed in game.h.
 *
 * ---------------------------------------------------------------------------
 * The follow camera (g_camera_follow)
 * ---------------------------------------------------------------------------
 * The camera orbits a focus point at the player's head, `cam_dist` metres
 * away, behind the heading by `cam_yaw` and above it by the elevation angle
 * `cam_elev`. Every update:
 *   1. Lag. The focus eases towards the head and cam_yaw towards
 *      heading + orbit offset, each by the factor k = r dt / (1 + r dt) (an
 *      implicit Euler step of an exponential decay of rate r: stable for any dt
 *      and close to frame-rate independent). If the eased focus is not in clear
 *      view of the head (a raycast hits), it snaps back to the head.
 *   2. Elevation. Raycasts from the focus test the orbit directions of
 *      elevation 15, 35, 55, 75 and 88 degrees; the first one with at least
 *      G_CAM_MIN_DIST of free space (plus the focus lag, so that the camera
 *      stays that far from the head) is the wanted elevation (when none has, the
 *      one with the most free space). The camera rises to it at once and eases
 *      back down later; if the eased elevation itself has less than
 *      that much free space it snaps to the wanted one. With a wall
 *      right behind the player the camera thus rises over the player instead of
 *      entering the wall.
 *   3. Distance. Along the chosen direction the free distance is the raycast
 *      hit distance minus G_CAM_WALL_MARGIN (E_NEAR + 0.1 m), capped at
 *      G_CAM_DIST. The camera distance snaps in to it at once and eases back
 *      out, so it never goes past a wall.
 *   4. Clearance. The position is pushed 0.3 m away from the sides of
 *      neighbouring cells whose top is above it (so the near plane does not
 *      cut into a wall the ray grazed) and kept G_CAM_FLOOR_GAP above the
 *      floor under it, unless that floor is more than G_CAM_MAX_RISE above
 *      the focus: then the camera is pulled in towards the focus until it is
 *      not (it never climbs onto a roof the ray missed).
 *   5. It looks at G_CAM_LOOK_UP above the focus: slightly down at the head.
 */
#include "game.h"
#include "data.h"

/* Lag rates (1/s) of the follow camera. */
#define G_RATE_FOCUS   E_FX(10)
#define G_RATE_YAW     E_FX(4)
#define G_RATE_ELEV    E_FX(2)
#define G_RATE_DIST    E_FX(3)

/* Lateral clearance kept between the camera and a wall. */
#define G_CAM_CLEARANCE E_FX_FRAC(3, 10)

/* Highest floor (plus G_CAM_FLOOR_GAP) the camera may be lifted onto, above
 * the focus: the top of the orbit (G_CAM_DIST straight up). A floor above that
 * pulls the camera in by G_CAM_PULL_STEP until it is not. */
#define G_CAM_MAX_RISE  G_CAM_DIST
#define G_CAM_PULL_STEP E_FX_FRAC(1, 4)

static g_state g_s;

static const e_angle g_cam_elevations[] = {
    G_CAM_ELEV, E_ANGLE_DEG(35), E_ANGLE_DEG(55), E_ANGLE_DEG(75), E_ANGLE_DEG(88)
};

g_state *g_get_state(void)
{
    return &g_s;
}

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static int g_held(const e_input *in, uint32_t button)
{
    return (in->held & button) != 0;
}

/* -1, 0 or +1 from a pair of buttons. */
static int g_axis(const e_input *in, uint32_t plus, uint32_t minus)
{
    return g_held(in, plus) - g_held(in, minus);
}

/* rate * dt for a rate in angle units per second. */
static int32_t g_angle_step(int32_t rate, e_fx dt)
{
    return (int32_t)(((int64_t)rate * dt) >> E_FX_SHIFT);
}

/* Fraction of the way to cover this update for an exponential lag of rate r:
 * r dt / (1 + r dt), in [0, 1). One division per call, a few per frame. */
static e_fx g_lag(e_fx rate, e_fx dt)
{
    e_fx x = e_fxmul(rate, dt);
    if (x <= 0) {
        return 0;
    }
    return e_fxdiv(x, E_FX_ONE + x);
}

static e_fx g_towards(e_fx a, e_fx b, e_fx k)
{
    return a + e_fxmul(b - a, k);
}

/* Eases angle a towards b along the shortest way. */
static e_angle g_angle_towards(e_angle a, e_angle b, e_fx k)
{
    int32_t d = (int16_t)(e_angle)(b - a);
    return (e_angle)(a + (e_angle)(int32_t)(((int64_t)d * k) >> E_FX_SHIFT));
}

static e_vec3 g_head(void)
{
    return e_v3(g_s.body.x, g_s.body.y + G_PLAYER_HEAD, g_s.body.z);
}

/* Unit direction from the focus to the camera for an orbit yaw and elevation:
 * behind the heading, `elev` above the horizon. */
static e_vec3 g_orbit_dir(e_angle yaw, e_angle elev)
{
    e_vec3 f = e_yaw_forward(yaw);
    e_fx ce = e_cos(elev), se = e_sin(elev);
    return e_v3(-e_fxmul(f.x, ce), se, -e_fxmul(f.z, ce));
}

/* The orbit point at distance d from the focus along the unit direction dir. */
static e_vec3 g_cam_point(e_vec3 dir, e_fx d)
{
    return e_vec3_add(g_s.cam_focus, e_vec3_scale(dir, d));
}

/* Free distance from `from` along the unit direction dir, up to len: the
 * raycast hit distance minus the wall margin (may be negative). */
static e_fx g_free_dist(const e_world *w, e_vec3 from, e_vec3 dir, e_fx len)
{
    e_vec3 to = e_vec3_add(from, e_vec3_scale(dir, len));
    e_fx t;
    if (!e_world_raycast(w, from, to, &t)) {
        return len;
    }
    return e_fxmul(t, len) - G_CAM_WALL_MARGIN;
}

/* 1 when the cell at (x, z) rises above height y. */
static int g_cell_above(const e_world *w, e_fx x, e_fx z, e_fx y)
{
    return e_cell_top(e_world_cell_at_pos(w, x, z)) > y;
}

/* Keeps the camera G_CAM_CLEARANCE away from the sides of the neighbouring
 * cells that rise above it (cells are 2 m, so this stays in its own cell). */
static void g_push_out(const e_world *w, e_vec3 *p)
{
    const e_fx r = G_CAM_CLEARANCE;
    e_fx y = p->y - r;
    e_fx cell_x0 = p->x & ~(E_CELL_SIZE - 1);
    e_fx cell_z0 = p->z & ~(E_CELL_SIZE - 1);

    if (p->x + r >= cell_x0 + E_CELL_SIZE && g_cell_above(w, p->x + r, p->z, y)) {
        p->x = cell_x0 + E_CELL_SIZE - r;
    } else if (p->x - r < cell_x0 && g_cell_above(w, p->x - r, p->z, y)) {
        p->x = cell_x0 + r;
    }
    if (p->z + r >= cell_z0 + E_CELL_SIZE && g_cell_above(w, p->x, p->z + r, y)) {
        p->z = cell_z0 + E_CELL_SIZE - r;
    } else if (p->z - r < cell_z0 && g_cell_above(w, p->x, p->z - r, y)) {
        p->z = cell_z0 + r;
    }
}

/* ------------------------------------------------------------------------- */
/* Player                                                                    */
/* ------------------------------------------------------------------------- */

/* Clamps v into [lo, hi]. */
static e_fx g_clamp(e_fx v, e_fx lo, e_fx hi)
{
    return e_fxmin(e_fxmax(v, lo), hi);
}

void g_place(e_engine *e, e_fx x, e_fx z, e_angle heading)
{
    const e_world *w = e_engine_world(e);
    const e_fx r = G_PLAYER_HALF_W;

    /* A footprint that straddles a wall would stand on top of it (the floor
     * under a box is its highest cell): keep it inside the cell of its centre
     * instead, against the wall. Cells are 2 m, the footprint 0.5 m. */
    if (e_world_floor_under(w, x, z, r) > e_world_height_at(w, x, z) + E_STEP_MAX) {
        e_fx cell_x0 = x & ~(E_CELL_SIZE - 1);
        e_fx cell_z0 = z & ~(E_CELL_SIZE - 1);
        x = g_clamp(x, cell_x0 + r, cell_x0 + E_CELL_SIZE - r);
        z = g_clamp(z, cell_z0 + r, cell_z0 + E_CELL_SIZE - r);
    }
    g_s.body.x = x;
    g_s.body.z = z;
    g_s.body.half_w = r;
    g_s.body.height = G_PLAYER_HEIGHT;
    g_s.body.y = e_world_floor_under(w, x, z, r);
    g_s.body.vy = 0;
    g_s.body.on_ground = 1;
    g_s.heading = heading;
    g_s.speed = 0;
    g_s.cam_orbit = 0;
    g_s.cam_snap = 1;
}

static void g_spawn(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    g_place(e, d->spawn_pos[0], d->spawn_pos[2], d->spawn_yaw);
}

static void g_player_update(e_engine *e, const e_input *in, e_fx dt)
{
    const e_world *w = e_engine_world(e);
    int move = g_axis(in, E_BTN_UP, E_BTN_DOWN);
    int turn = g_axis(in, E_BTN_LEFT, E_BTN_RIGHT);
    e_vec3 f;

    /* Turning works in the air too; it does not change the momentum. */
    g_s.heading = (e_angle)(g_s.heading + (e_angle)(turn * g_angle_step(G_TURN_RATE, dt)));

    if (g_s.body.on_ground) {
        e_fx want = move * G_WALK_SPEED;
        e_fx step = e_fxmul(G_ACCEL, dt);
        if (g_held(in, E_BTN_A)) {
            want = e_fxmul(want, G_RUN_FACTOR);
        }
        if (g_s.speed < want) {
            g_s.speed = e_fxmin(g_s.speed + step, want);
        } else {
            g_s.speed = e_fxmax(g_s.speed - step, want);
        }
        if (in->pressed & E_BTN_B) {
            g_s.body.vy = G_JUMP_SPEED;
        }
    }

    f = e_yaw_forward(g_s.heading);
    e_world_move_box(w, &g_s.body, e_fxmul(e_fxmul(f.x, g_s.speed), dt),
                     e_fxmul(e_fxmul(f.z, g_s.speed), dt), dt);
}

/* ------------------------------------------------------------------------- */
/* Cameras                                                                   */
/* ------------------------------------------------------------------------- */

static void g_camera_follow(e_engine *e, const e_input *in, e_fx dt)
{
    const e_world *w = e_engine_world(e);
    e_camera *cam = e_engine_camera(e);
    e_vec3 head = g_head();
    e_vec3 dir, pos;
    e_angle want_elev = g_cam_elevations[0];
    e_fx best = E_FX_MIN, free_d, min_d, floor_y;
    int snap = g_s.cam_snap;
    unsigned i;

    /* 1. Lag of the focus and the yaw. */
    g_s.cam_orbit = (e_angle)(g_s.cam_orbit +
        (e_angle)(g_axis(in, E_BTN_L, E_BTN_R) * g_angle_step(G_CAM_ORBIT_RATE, dt)));
    if (snap) {
        g_s.cam_focus = head;
        g_s.cam_yaw = (e_angle)(g_s.heading + g_s.cam_orbit);
    } else {
        e_fx k = g_lag(G_RATE_FOCUS, dt);
        g_s.cam_focus = e_v3(g_towards(g_s.cam_focus.x, head.x, k),
                             g_towards(g_s.cam_focus.y, head.y, k),
                             g_towards(g_s.cam_focus.z, head.z, k));
        g_s.cam_yaw = g_angle_towards(g_s.cam_yaw, (e_angle)(g_s.heading + g_s.cam_orbit),
                                      g_lag(G_RATE_YAW, dt));
        if (e_world_raycast(w, head, g_s.cam_focus, NULL)) {
            g_s.cam_focus = head;
        }
    }

    /* 2. Wanted elevation: the lowest one with enough free space. The focus
     * lags behind the head, so the minimum distance from the focus grows by
     * that lag to stay G_CAM_MIN_DIST from the head. */
    min_d = G_CAM_MIN_DIST + e_vec3_length(e_vec3_sub(head, g_s.cam_focus));
    for (i = 0; i < E_ARRAY_COUNT(g_cam_elevations); i++) {
        e_fx d = g_free_dist(w, g_s.cam_focus, g_orbit_dir(g_s.cam_yaw, g_cam_elevations[i]),
                             G_CAM_DIST);
        if (d > best) {
            best = d;
            want_elev = g_cam_elevations[i];
        }
        if (d >= min_d) {
            want_elev = g_cam_elevations[i];
            break;
        }
    }
    if (snap || (int16_t)want_elev >= (int16_t)g_s.cam_elev) {
        g_s.cam_elev = want_elev;
    } else {
        g_s.cam_elev = g_angle_towards(g_s.cam_elev, want_elev, g_lag(G_RATE_ELEV, dt));
    }
    dir = g_orbit_dir(g_s.cam_yaw, g_s.cam_elev);
    free_d = g_free_dist(w, g_s.cam_focus, dir, G_CAM_DIST);
    if (free_d < min_d && g_s.cam_elev != want_elev) {
        g_s.cam_elev = want_elev;
        dir = g_orbit_dir(g_s.cam_yaw, g_s.cam_elev);
        free_d = g_free_dist(w, g_s.cam_focus, dir, G_CAM_DIST);
    }
    free_d = e_fxmax(free_d, 0);

    /* 3. Distance: in at once, out with lag. */
    if (snap || free_d < g_s.cam_dist) {
        g_s.cam_dist = free_d;
    } else {
        g_s.cam_dist = g_towards(g_s.cam_dist, free_d, g_lag(G_RATE_DIST, dt));
    }

    /* 4. Clearance from walls and floor. A floor far above the focus means
     * the point is over a column the raycast did not stop at: lifting the
     * camera onto it would put it on a roof, looking at the sky. Pull it in
     * towards the focus instead, until the floor under it is reachable. */
    pos = g_cam_point(dir, g_s.cam_dist);
    g_push_out(w, &pos);
    floor_y = e_world_height_at(w, pos.x, pos.z) + G_CAM_FLOOR_GAP;
    while (floor_y > g_s.cam_focus.y + G_CAM_MAX_RISE && g_s.cam_dist > 0) {
        g_s.cam_dist = e_fxmax(g_s.cam_dist - G_CAM_PULL_STEP, 0);
        pos = g_cam_point(dir, g_s.cam_dist);
        g_push_out(w, &pos);
        floor_y = e_world_height_at(w, pos.x, pos.z) + G_CAM_FLOOR_GAP;
    }
    pos.y = e_fxmax(pos.y, floor_y);

    /* 5. Look slightly down at the head. */
    cam->pos = pos;
    cam->yaw = g_s.cam_yaw;
    e_camera_look_at(cam, e_v3(g_s.cam_focus.x, g_s.cam_focus.y + G_CAM_LOOK_UP,
                               g_s.cam_focus.z));
    g_s.cam_snap = 0;
}

static void g_camera_fly(e_engine *e, const e_input *in, e_fx dt)
{
    e_camera *cam = e_engine_camera(e);
    int move = g_axis(in, E_BTN_UP, E_BTN_DOWN);
    int strafe = g_axis(in, E_BTN_R, E_BTN_L);
    int rise = g_axis(in, E_BTN_A, E_BTN_B);
    e_fx step = e_fxmul(G_FLY_SPEED, dt);
    e_fx sy, cy, sp, cp;

    cam->yaw = (e_angle)(cam->yaw +
        (e_angle)(g_axis(in, E_BTN_LEFT, E_BTN_RIGHT) * g_angle_step(G_FLY_TURN_RATE, dt)));
    cam->pitch = e_camera_clamp_pitch((e_angle)(cam->pitch +
        (e_angle)(g_axis(in, E_BTN_X, E_BTN_Y) * g_angle_step(G_FLY_TURN_RATE, dt))));

    sy = e_sin(cam->yaw);
    cy = e_cos(cam->yaw);
    sp = e_sin(cam->pitch);
    cp = e_cos(cam->pitch);
    /* forward = (-sin y cos p, sin p, -cos y cos p), right = (cos y, 0, -sin y) */
    cam->pos.x += move * e_fxmul(-e_fxmul(sy, cp), step) + strafe * e_fxmul(cy, step);
    cam->pos.y += move * e_fxmul(sp, step) + rise * step;
    cam->pos.z += move * e_fxmul(-e_fxmul(cy, cp), step) - strafe * e_fxmul(sy, step);
}

/* ------------------------------------------------------------------------- */
/* Hooks                                                                     */
/* ------------------------------------------------------------------------- */

void g_init(e_engine *e)
{
    static const e_input none = { 0, 0 };
    g_s.debug = 0;
    g_s.frames = 0;
    g_s.cam_elev = G_CAM_ELEV;
    g_s.cam_dist = G_CAM_DIST;
    g_spawn(e);
    g_camera_follow(e, &none, 0);
}

void g_update(e_engine *e, const e_input *in, e_fx dt)
{
    g_s.frames++;
    if (in->pressed & E_BTN_START) {
        g_s.debug = (uint8_t)!g_s.debug;
        g_s.cam_snap = 1;
    }

    if (g_s.debug) {
        g_camera_fly(e, in, dt);
    } else {
        if (in->pressed & E_BTN_SELECT) {
            g_spawn(e);
        }
        g_player_update(e, in, dt);
        g_camera_follow(e, in, dt);
    }

    e_draw_prefab(e, DATA_PLAYER_PREFAB, e_v3(g_s.body.x, g_s.body.y, g_s.body.z),
                  g_s.heading);
}
