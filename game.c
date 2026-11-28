/*
 * game.c - gameplay (task T8, split by T11): g_init / g_update and the frame
 * order of game.h, the player (which character of the pool it is), and a
 * GTA III-like third-person camera. The character movement is in
 * g_character.c, the cars in g_vehicle.c, the brains in g_ai.c.
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation.
 * The controls and the frame order are listed in game.h.
 *
 * ---------------------------------------------------------------------------
 * The follow camera (g_camera_follow)
 * ---------------------------------------------------------------------------
 * The camera orbits a focus point at the player's head (or above the car the
 * player drives), `cam_dist` metres away, behind the heading by `cam_yaw` and
 * above it by the elevation angle `cam_elev`. The full distance is
 * G_CAM_DIST on foot and G_VEH_CAM_DIST while driving (the "target" below).
 * Every update:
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
 *      the full distance. The camera distance snaps in to it at once and eases back
 *      out, so it never goes past a wall.
 *   4. Clearance. The position is pushed 0.3 m away from the sides of
 *      neighbouring cells whose top is above it (so the near plane does not
 *      cut into a wall the ray grazed) and kept G_CAM_FLOOR_GAP above the
 *      floor under it, unless that floor is more than the full distance above
 *      the focus: then the camera is pulled in towards the focus until it is
 *      not (it never climbs onto a roof the ray missed).
 *   5. It looks at G_CAM_LOOK_UP above the focus: slightly down at the head.
 */
#include "game.h"
#include "data.h" /* DATA_TAG_DOOR, DATA_PROP_TO_*: without them doors are compiled out */

#include <string.h>

/* Lag rates (1/s) of the follow camera. */
#define G_RATE_FOCUS   E_FX(10)
#define G_RATE_YAW     E_FX(4)
#define G_RATE_ELEV    E_FX(2)
#define G_RATE_DIST    E_FX(3)

/* Lateral clearance kept between the camera and a wall. */
#define G_CAM_CLEARANCE E_FX_FRAC(3, 10)

/* A floor (plus G_CAM_FLOOR_GAP) higher above the focus than the full camera
 * distance (the top of the orbit) pulls the camera in by G_CAM_PULL_STEP
 * until it is not. */
#define G_CAM_PULL_STEP E_FX_FRAC(1, 4)

/* Budgets of the living city (plan.md 5.3b). Every character and car can be
 * queued for drawing in one frame; indices fit in the int8_t fields; the
 * pools and the game state, all static, take at most 1.5 KB (12 x 76 B +
 * 8 x 56 B + 32 B = 1392 B with 4-byte alignment, M6). */
E_STATIC_ASSERT(G_MAX_CHARACTERS + G_MAX_VEHICLES + G_WPN_MAX_IMPACTS + 4 <= E_MAX_DYNAMIC,
                every_character_car_impact_and_a_few_weapons_can_be_drawn);
E_STATIC_ASSERT(G_MAX_CHARACTERS <= 127 && G_MAX_VEHICLES <= 127, pool_indices_fit_in_int8);
E_STATIC_ASSERT(sizeof(g_character) * G_MAX_CHARACTERS + sizeof(g_vehicle) * G_MAX_VEHICLES +
                    sizeof(g_state) <= 1536,
                living_city_pools_fit_in_1_5_kb);

static g_state g_s;

static const e_angle g_cam_elevations[] = {
    G_CAM_ELEV, E_ANGLE_DEG(35), E_ANGLE_DEG(55), E_ANGLE_DEG(75), E_ANGLE_DEG(88)
};

/* What the follow camera orbits this frame. */
typedef struct g_cam_target {
    e_vec3  head;       /* the point the focus eases towards */
    e_angle heading;    /* the camera sits behind it (plus the orbit offset) */
    e_fx    dist;       /* full distance from the focus */
} g_cam_target;

g_state *g_get_state(void)
{
    return &g_s;
}

g_character *g_player(void)
{
    return g_character_get(g_s.player);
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

/* The car the player drives, or NULL on foot. */
static g_vehicle *g_player_vehicle(void)
{
    const g_character *p = g_player();
    if (!(p->flags & G_CHAR_IN_VEHICLE)) {
        return NULL;
    }
    return g_vehicle_get(p->vehicle);
}

static g_cam_target g_camera_target(void)
{
    const g_character *p = g_player();
    const g_vehicle *v = g_player_vehicle();
    g_cam_target t;
    if (v != NULL) {
        t.head = e_v3(v->body.x, v->body.y + G_VEH_CAM_HEIGHT, v->body.z);
        t.heading = v->heading;
        t.dist = G_VEH_CAM_DIST;
    } else {
        /* A dead player lies on the floor: look down at the body. */
        e_fx head = (p->flags & G_CHAR_DEAD) ? G_CAM_DEAD_FOCUS : G_PLAYER_HEAD;
        t.head = e_v3(p->body.x, p->body.y + head, p->body.z);
        t.heading = p->heading;
        t.dist = g_s.cam_foot_dist;
    }
    return t;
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

/* 1 when the surface at (x, z) (a cell, or a building's volume) rises above
 * height y. */
static int g_cell_above(const e_world *w, e_fx x, e_fx z, e_fx y)
{
    return e_world_height_at(w, x, z) > y;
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

void g_place(e_engine *e, e_fx x, e_fx z, e_angle heading)
{
    g_character *p = g_player();
    if (p->flags & G_CHAR_IN_VEHICLE) {
        g_vehicle_exit(e, p->vehicle);
    }
    g_character_place(e, p, x, z, heading);
    g_s.cam_orbit = 0;
    g_s.cam_snap = 1;
}

/* Respawn: the player, revived if dead (full health, its weapons and ammo
 * kept), out of its car, at the spawn point. */
static void g_spawn(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    g_character_revive(g_s.player);
    g_place(e, d->spawn_pos[0], d->spawn_pos[2], d->spawn_yaw);
}

int g_set_player(int index)
{
    g_character *next = g_character_get(index);
    g_character *prev = g_character_get(g_s.player);
    if (!g_character_alive(next)) {
        return 0;   /* free slot or corpse: the controls stay where they are */
    }
    if (prev != NULL && prev != next && prev->ctrl == G_CTRL_PLAYER) {
        prev->ctrl = prev->default_ctrl;
        /* Its last input must not keep it walking: its own controller (or
         * none) writes its intent from now on. */
        memset(&prev->intent, 0, sizeof(prev->intent));
    }
    next->ctrl = G_CTRL_PLAYER;
    g_s.player = (int8_t)index;
    g_s.cam_orbit = 0;
    g_s.cam_snap = 1;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Cameras                                                                   */
/* ------------------------------------------------------------------------- */

static void g_camera_follow(e_engine *e, const e_input *in, e_fx dt)
{
    const e_world *w = e_engine_world(e);
    e_camera *cam = e_engine_camera(e);
    g_cam_target target = g_camera_target();
    e_vec3 head = target.head;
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
        g_s.cam_yaw = (e_angle)(target.heading + g_s.cam_orbit);
    } else {
        e_fx k = g_lag(G_RATE_FOCUS, dt);
        g_s.cam_focus = e_v3(g_towards(g_s.cam_focus.x, head.x, k),
                             g_towards(g_s.cam_focus.y, head.y, k),
                             g_towards(g_s.cam_focus.z, head.z, k));
        g_s.cam_yaw = g_angle_towards(g_s.cam_yaw, (e_angle)(target.heading + g_s.cam_orbit),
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
                             target.dist);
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
    free_d = g_free_dist(w, g_s.cam_focus, dir, target.dist);
    if (free_d < min_d && g_s.cam_elev != want_elev) {
        g_s.cam_elev = want_elev;
        dir = g_orbit_dir(g_s.cam_yaw, g_s.cam_elev);
        free_d = g_free_dist(w, g_s.cam_focus, dir, target.dist);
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
    while (floor_y > g_s.cam_focus.y + target.dist && g_s.cam_dist > 0) {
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
/* Simulation (steps 4 and 5 of the frame order in game.h)                   */
/* ------------------------------------------------------------------------- */

/* Clears the one-shot bits (JUMP, USE) of an intent once applied. */
static void g_consume(g_intent *it)
{
    it->buttons = (uint8_t)(it->buttons & ~G_INTENT_ONESHOT);
}

/* Characters on foot, in pool order: step, then USE tries to get into a car.
 * The player is frozen in debug mode. */
static int g_door(e_engine *e, const g_character *ch);

static void g_step_characters(e_engine *e, e_fx dt)
{
    int i;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        g_character *ch = g_character_get(i);
        int use;
        if ((ch->flags & (G_CHAR_ACTIVE | G_CHAR_IN_VEHICLE)) != G_CHAR_ACTIVE ||
            (g_s.debug && i == g_s.player)) {
            continue;
        }
        if (ch->flags & G_CHAR_DEAD) {
            /* A corpse only falls; its intent is ignored. */
            memset(&ch->intent, 0, sizeof(ch->intent));
            g_character_step(e, ch, &ch->intent, dt);
            continue;
        }
        g_character_step(e, ch, &ch->intent, dt);
        if (ch->intent.buttons & G_INTENT_NEXT_WEAPON) {
            g_weapon_next(ch);
        }
        /* Consumed before entering: the car's step of this frame must not
         * read the same USE as "leave the car". */
        use = (ch->intent.buttons & G_INTENT_USE) != 0;
        g_consume(&ch->intent);
        if (use && !(i == g_s.player && g_door(e, ch))) {
            g_vehicle_try_enter(e, i);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Scenes                                                                    */
/* ------------------------------------------------------------------------- */

/* The on-foot camera distance of the current scene. */
static e_fx g_scene_cam_dist(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    return d->camera_dist > 0 ? d->camera_dist : G_CAM_DIST;
}

int g_scene_switch(e_engine *e, int scene, int spawn)
{
    const e_game_data *d = e_engine_world(e)->data;
    const e_game_data *next;
    const e_spawn *sp;
    g_character keep, *p;
    int player;

    if (d->scenes == NULL || scene < 0 || scene >= d->nscenes) return 0;
    next = d->scenes[scene];
    if (spawn < 0 || spawn >= next->nspawns) return 0;
    p = g_player();
    if (p->flags & G_CHAR_IN_VEHICLE) g_vehicle_exit(e, p->vehicle);
    keep = *p;
    if (!e_set_scene(e, next)) return 0;

    /* Only the player's state goes along. */
    g_characters_reset();
    g_vehicles_reset();
    g_weapons_reset();
    g_s.player = -1;
    sp = &next->spawns[spawn];
    player = g_character_spawn(e, sp->pos[0], sp->pos[2], sp->yaw, G_CTRL_NONE,
                               G_CHAR_PERSISTENT);
    E_ASSERT(player >= 0);
    p = g_character_get(player);
    p->prefab = keep.prefab;
    p->weapon = keep.weapon;
    memcpy(p->ammo, keep.ammo, sizeof(p->ammo));
    if (keep.flags & G_CHAR_DEAD) {
        g_character_kill(e, player, -1);
        p->dead_time = keep.dead_time;
    } else {
        p->health = keep.health;
    }
    g_set_player(player);
    g_ai_init(e);
    g_s.cam_foot_dist = g_scene_cam_dist(e);
    g_s.cam_dist = g_s.cam_foot_dist;
    g_s.next_scene = -1;
    g_s.cutscene = 0; /* e_set_scene ended it */
    return 1;
}

#if defined(DATA_TAG_DOOR) && defined(DATA_PROP_TO_SCENE) && defined(DATA_PROP_TO_SPAWN)
/* The player pressed USE on foot: inside a door zone (tag door, props
 * to_scene and to_spawn), asks for that scene and returns 1. */
static int g_door(e_engine *e, const g_character *ch)
{
    const e_world *w = e_engine_world(e);
    e_world_zone z[4];
    int n = e_world_zones_at(w, e_v3(ch->body.x, ch->body.y + E_FX(1), ch->body.z), z, 4), k;
    for (k = 0; k < n && k < 4; k++) {
        int32_t scene, spawn;
        if (z[k].tag != DATA_TAG_DOOR ||
            !e_world_prop(w, z[k].instance, DATA_PROP_TO_SCENE, &scene) ||
            !e_world_prop(w, z[k].instance, DATA_PROP_TO_SPAWN, &spawn))
            continue;
        g_s.next_scene = (int16_t)scene;
        g_s.next_spawn = (int16_t)spawn;
        return 1;
    }
    return 0;
}
#else
/* No door in the game data. */
static int g_door(e_engine *e, const g_character *ch)
{
    (void)e;
    (void)ch;
    return 0;
}
#endif

/* Cars, in pool order, each with its driver's intent (a zero intent without
 * a driver). The car the player drives is frozen in debug mode. */
static void g_step_vehicles(e_engine *e, e_fx dt)
{
    static const g_intent none = { 0, 0, 0, { 0, 0, 0 } };
    int i;
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        g_vehicle *v = g_vehicle_get(i);
        g_character *driver;
        if (!(v->flags & G_VEH_ACTIVE)) {
            continue;
        }
        driver = g_character_get(v->driver);
        if (driver == NULL) {
            g_vehicle_step(e, v, &none, dt);
        } else if (!(g_s.debug && v->driver == g_s.player)) {
            g_vehicle_step(e, v, &driver->intent, dt);
            g_consume(&driver->intent);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Hooks                                                                     */
/* ------------------------------------------------------------------------- */

void g_init(e_engine *e)
{
    static const e_input none = { 0, 0 };
    const e_game_data *d = e_engine_world(e)->data;
    int player;

    g_s.debug = 0;
    g_s.cutscene = 0;
    g_s.frames = 0;
    g_s.cam_elev = G_CAM_ELEV;
    g_s.cam_foot_dist = g_scene_cam_dist(e);
    g_s.cam_dist = g_s.cam_foot_dist;
    g_s.next_scene = -1;

    /* Empty pools, then the protagonist at the spawn point: persistent, and
     * standing still whenever it is not the player. */
    g_characters_reset();
    g_vehicles_reset();
    g_s.player = -1;
    player = g_character_spawn(e, d->spawn_pos[0], d->spawn_pos[2], d->spawn_yaw, G_CTRL_NONE,
                               G_CHAR_PERSISTENT);
    E_ASSERT(player >= 0);
    g_set_player(player);   /* orbit offset 0, camera snapped behind */
    g_weapons_reset();
    g_hud_reset();
    g_weapon_give(g_character_get(player), G_WPN_PISTOL, G_WPN_START_PISTOL_AMMO);
    g_weapon_give(g_character_get(player), G_WPN_RIFLE, G_WPN_START_RIFLE_AMMO);
    g_character_get(player)->weapon = G_WPN_NONE;   /* hands until SELECT */
    g_ai_init(e);

    g_camera_follow(e, &none, 0);
    g_cutscene_intro(e);
}

void g_update(e_engine *e, const e_input *input, e_fx dt)
{
    e_input frame = *input;
    const e_input *in = &frame;
    g_character *p;

    /* 0. A cutscene has the frame to itself. */
    g_s.frames++;
    g_hud_update(dt);
    if (g_cutscene_update(e, &frame, dt)) return;

    /* 1. Debug toggle. */
    if (in->pressed & E_BTN_START) {
        g_s.debug = (uint8_t)!g_s.debug;
        g_s.cam_snap = 1;
    }

    /* 2. Player controller, and respawn: SELECT in debug mode, or a dead
     *    player once dead for G_PLAYER_RESPAWN_TIME (in play mode). */
    p = g_player();
    if ((g_s.debug && (in->pressed & E_BTN_SELECT)) ||
        (!g_s.debug && (p->flags & G_CHAR_DEAD) &&
         p->dead_time >= G_CHAR_DEAD_TICKS(G_PLAYER_RESPAWN_TIME))) {
        g_spawn(e);
    }
    if (g_s.debug || (p->flags & G_CHAR_DEAD)) {
        memset(&p->intent, 0, sizeof(p->intent));   /* input ignored */
    } else {
        p->intent = g_intent_from_input(in);
    }

    /* 3. Brains. 4 and 5. Everything moves. */
    g_ai_update(e, dt);
    g_step_characters(e, dt);
    g_weapon_update(e, dt);
    g_step_vehicles(e, dt);
    g_characters_tick(dt);

    /* 5c. A door asked for another scene: go there now that nothing moves. */
    if (g_s.next_scene >= 0) {
        g_scene_switch(e, g_s.next_scene, g_s.next_spawn);
        g_s.next_scene = -1;
    }

    /* 6. Camera. */
    if (g_s.debug) {
        g_camera_fly(e, in, dt);
    } else {
        g_camera_follow(e, in, dt);
    }

    /* 7. Drawing. */
    g_characters_draw(e);
    g_vehicle_draw(e);
    g_weapon_draw(e);
    g_hud_draw(e);
}
