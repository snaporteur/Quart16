/*
 * game.c - g_init / g_update and the frame order of game.h, the player (which
 * character of the pool it is) and the camera: the engine's follow camera
 * (e_game_camera.h) on the player or its car, or the debug free camera. The
 * character movement is in g_character.c, the cars in g_vehicle.c, the brains
 * in g_ai.c.
 *
 * Same rules as the engine: C99, fixed point only (no float), no heap
 * allocation. The controls and the frame order are listed in game.h.
 */
#include "game.h"
#include "data.h" /* DATA_TAG_DOOR, DATA_PROP_TO_*: without them doors are compiled out */

#include <string.h>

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

/* The follow camera (e_game_camera.h). */
static const e_follow_cam_config g_cam_config = {
    .distance = G_CAM_DIST,
    .elevations = { G_CAM_ELEV, E_ANGLE_DEG(35), E_ANGLE_DEG(55), E_ANGLE_DEG(75),
                    E_ANGLE_DEG(88) },
    .nelevations = 5,
    .min_dist = G_CAM_MIN_DIST,
    .wall_margin = G_CAM_WALL_MARGIN,
    .floor_gap = G_CAM_FLOOR_GAP,
    .clearance = E_FX_FRAC(3, 10),      /* from the sides of walls */
    .pull_step = E_FX_FRAC(1, 4),
    .look_up = G_CAM_LOOK_UP,
    .orbit_rate = G_CAM_ORBIT_RATE,
    .rate_focus = E_FX(10),             /* lag rates, 1/s */
    .rate_yaw = E_FX(4),
    .rate_elev = E_FX(2),
    .rate_dist = E_FX(3),
};

static const e_fly_cam_config g_fly_config = { G_FLY_SPEED, G_FLY_TURN_RATE };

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

static e_cam_target g_camera_target(void)
{
    const g_character *p = g_player();
    const g_vehicle *v = g_player_vehicle();
    e_cam_target t;
    if (v != NULL) {
        t.head = e_v3(v->body.x, v->body.y + G_VEH_CAM_HEIGHT, v->body.z);
        t.heading = v->heading;
        t.dist = G_VEH_CAM_DIST;
    } else {
        /* A dead player lies on the floor: look down at the body. */
        e_fx head = (p->flags & G_CHAR_DEAD) ? G_CAM_DEAD_FOCUS : G_PLAYER_HEAD;
        t.head = e_v3(p->body.x, p->body.y + head, p->body.z);
        t.heading = p->heading;
        t.dist = g_s.cam.full_dist;
    }
    return t;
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
    e_follow_cam_cut(&g_s.cam);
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
    e_follow_cam_cut(&g_s.cam);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Cameras                                                                   */
/* ------------------------------------------------------------------------- */

static void g_camera_follow(e_engine *e, const e_input *in, e_fx dt)
{
    e_cam_target t = g_camera_target();
    e_follow_cam_update(&g_s.cam, &g_cam_config, e_engine_world(e), e_engine_camera(e), &t,
                        g_axis(in, E_BTN_L, E_BTN_R) * E_FX_ONE, dt);
}

static void g_camera_fly(e_engine *e, const e_input *in, e_fx dt)
{
    e_fly_cam_input c;
    c.move = g_axis(in, E_BTN_UP, E_BTN_DOWN) * E_FX_ONE;
    c.strafe = g_axis(in, E_BTN_R, E_BTN_L) * E_FX_ONE;
    c.rise = g_axis(in, E_BTN_A, E_BTN_B) * E_FX_ONE;
    c.turn = g_axis(in, E_BTN_LEFT, E_BTN_RIGHT) * E_FX_ONE;
    c.pitch = g_axis(in, E_BTN_X, E_BTN_Y) * E_FX_ONE;
    e_fly_cam_update(e_engine_camera(e), &g_fly_config, &c, dt);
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
    e_follow_cam_set_scene(&g_s.cam, &g_cam_config, next);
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
    e_follow_cam_init(&g_s.cam, &g_cam_config, d);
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
        g_s.cam.snap = 1;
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
