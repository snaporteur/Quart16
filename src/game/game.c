/*
 * game.c - g_init / g_update and the frame order of game.h: the engine's
 * gameplay modules started with the demo's definitions (g_defs.c), the
 * player's buttons, respawn, doors and scenes, and which camera follows what.
 * The characters, cars, AI and cameras are the engine's (e_play.h).
 *
 * Same rules as the engine: C99, fixed point only (no float), no heap
 * allocation. The controls and the frame order are listed in game.h.
 */
#include "game.h"
#include "data.h" /* DATA_TAG_DOOR, DATA_PROP_TO_*: without them doors are compiled out */

#include <string.h>

/* Budgets of the living city. Every character and car can be queued for drawing
 * in one frame; their pools (engine heap) and the game state take at most
 * 1.5 KB (12 x 76 B + 8 x 56 B + 40 B with 4-byte alignment). */
E_STATIC_ASSERT(G_MAX_CHARACTERS + G_MAX_VEHICLES + G_WPN_MAX_IMPACTS + 4 <= E_MAX_DYNAMIC,
                every_character_car_impact_and_a_few_weapons_can_be_drawn);
E_STATIC_ASSERT(G_MAX_CHARACTERS <= E_MAX_ACTORS && G_MAX_VEHICLES <= E_MAX_VEHICLES,
                the_pools_fit_the_engine_limits);
E_STATIC_ASSERT(sizeof(e_actor) * G_MAX_CHARACTERS + sizeof(e_vehicle) * G_MAX_VEHICLES +
                    sizeof(g_state) <= 1536,
                living_city_pools_fit_in_1_5_kb);

static g_state g_s;
/* The engine of g_init, for the accessors without one (g_player). */
static e_engine *g_engine;

g_state *g_get_state(void)
{
    return &g_s;
}

e_actor *g_player(void)
{
    return e_actor_player(g_engine);
}

int g_player_index(void)
{
    return e_actors_player(g_engine);
}

/* ------------------------------------------------------------------------- */
/* Controls                                                                  */
/* ------------------------------------------------------------------------- */

/* -E_FX_ONE, 0 or E_FX_ONE from a pair of held buttons. */
static e_fx g_axis(const e_input *in, uint32_t plus, uint32_t minus)
{
    return (((in->held & plus) != 0) - ((in->held & minus) != 0)) * E_FX_ONE;
}

e_intent g_intent_from_input(const e_input *in)
{
    e_intent it;
    memset(&it, 0, sizeof(it));
    it.move = g_axis(in, E_BTN_UP, E_BTN_DOWN);
    it.turn = g_axis(in, E_BTN_LEFT, E_BTN_RIGHT);
    if (in->held & E_BTN_A) {
        it.buttons |= E_INTENT_RUN;
    }
    if (in->pressed & E_BTN_B) {
        it.buttons |= E_INTENT_JUMP;
    }
    if (in->pressed & G_BTN_USE) {
        it.buttons |= E_INTENT_USE;
    }
    if (in->held & G_BTN_FIRE) {
        it.buttons |= G_INTENT_FIRE;
    }
    if (in->pressed & G_BTN_NEXT_WEAPON) {
        it.buttons |= G_INTENT_NEXT_WEAPON;
    }
    return it;
}

/* ------------------------------------------------------------------------- */
/* Player                                                                    */
/* ------------------------------------------------------------------------- */

void g_place(e_engine *e, e_fx x, e_fx z, e_angle heading)
{
    e_actor *p = g_player();
    if (p->flags & E_ACTOR_IN_VEHICLE) {
        e_vehicle_exit(e, p->vehicle);
    }
    e_actor_place(e, p, x, z, heading);
    e_follow_cam_cut(&g_s.cam);
}

/* Respawn: the player, revived if dead (full health, its weapons and ammo
 * kept), out of its car, at the spawn point. */
static void g_spawn(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    e_actor_revive(e, g_player_index());
    g_place(e, d->spawn_pos[0], d->spawn_pos[2], d->spawn_yaw);
}

int g_set_player(int index)
{
    if (!e_actor_set_player(g_engine, index)) {
        return 0;
    }
    e_follow_cam_cut(&g_s.cam);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Cameras                                                                   */
/* ------------------------------------------------------------------------- */

/* The follow camera on the player, or on its car; L / R orbit. */
static void g_camera_follow(e_engine *e, const e_input *in, e_fx dt)
{
    e_cam_target t = e_play_camera_target(e, g_player_index(), g_s.cam.full_dist);
    e_follow_cam_update(&g_s.cam, &g_camera_config, e_engine_world(e), e_engine_camera(e), &t,
                        g_axis(in, E_BTN_L, E_BTN_R), dt);
}

static void g_camera_fly(e_engine *e, const e_input *in, e_fx dt)
{
    e_fly_cam_input c;
    c.move = g_axis(in, E_BTN_UP, E_BTN_DOWN);
    c.strafe = g_axis(in, E_BTN_R, E_BTN_L);
    c.rise = g_axis(in, E_BTN_A, E_BTN_B);
    c.turn = g_axis(in, E_BTN_LEFT, E_BTN_RIGHT);
    c.pitch = g_axis(in, E_BTN_X, E_BTN_Y);
    e_fly_cam_update(e_engine_camera(e), &g_fly_config, &c, dt);
}

/* ------------------------------------------------------------------------- */
/* Scenes                                                                    */
/* ------------------------------------------------------------------------- */

int g_scene_switch(e_engine *e, int scene, int spawn)
{
    const e_game_data *d = e_engine_world(e)->data;
    const e_game_data *next;
    const e_spawn *sp;
    e_actor keep, *p;
    g_arms arms;
    int player;

    if (d->scenes == NULL || scene < 0 || scene >= d->nscenes) return 0;
    next = d->scenes[scene];
    if (spawn < 0 || spawn >= next->nspawns) return 0;
    p = g_player();
    if (p->flags & E_ACTOR_IN_VEHICLE) e_vehicle_exit(e, p->vehicle);
    keep = *p;
    arms = *g_weapon_arms(g_player_index());
    if (!e_set_scene(e, next)) return 0;

    /* Only the player's state goes along. */
    e_play_reset(e);
    g_weapons_reset();
    sp = &next->spawns[spawn];
    player = e_actor_spawn(e, keep.type, sp->pos[0], sp->pos[2], sp->yaw, E_CTRL_NONE,
                           E_ACTOR_PERSISTENT);
    E_ASSERT(player >= 0);
    p = e_actor_get(e, player);
    p->prefab = keep.prefab;
    arms.fire_cd = 0;
    *g_weapon_arms(player) = arms;
    g_set_player(player); /* before a corpse is made of it again */
    if (keep.flags & E_ACTOR_DEAD) {
        e_actor_kill(e, player, -1);
        p->dead_time = keep.dead_time;
    } else {
        p->health = keep.health;
    }
    e_follow_cam_set_scene(&g_s.cam, &g_camera_config, next);
    g_s.next_scene = -1;
    g_s.cutscene = 0; /* e_set_scene ended it */
    return 1;
}

#if defined(DATA_TAG_DOOR) && defined(DATA_PROP_TO_SCENE) && defined(DATA_PROP_TO_SPAWN)
/* The player pressed USE on foot: inside a door zone (tag door, props
 * to_scene and to_spawn), asks for that scene and returns 1. */
static int g_door(e_engine *e, const e_actor *ch)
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
static int g_door(e_engine *e, const e_actor *ch)
{
    (void)e;
    (void)ch;
    return 0;
}
#endif

/* ------------------------------------------------------------------------- */
/* The game's part of the engine's frame                                     */
/* ------------------------------------------------------------------------- */

/* A living character on foot moved: switch weapons; the player's USE at a door
 * takes the door (not a car). */
static int g_actor_acted(e_engine *e, int actor, void *user)
{
    const e_actor *ch = e_actor_get(e, actor);
    (void)user;
    if (ch->intent.buttons & G_INTENT_NEXT_WEAPON) {
        g_weapon_next(actor);
    }
    return (ch->intent.buttons & E_INTENT_USE) && actor == g_player_index() && g_door(e, ch);
}

/* Every character moved: the shots. */
static void g_actors_done(e_engine *e, e_fx dt, void *user)
{
    (void)user;
    g_weapon_update(e, dt);
}

static const e_play_hooks g_hooks = { g_actor_acted, g_actors_done, NULL };

/* What happens to the characters and cars: the place for the game's rules. */
static void g_on_event(e_engine *e, const e_play_event *ev, void *user)
{
    (void)e;
    (void)user;
    g_weapon_on_event(ev);
}

/* ------------------------------------------------------------------------- */
/* Hooks                                                                     */
/* ------------------------------------------------------------------------- */

void g_init(e_engine *e)
{
    static const e_input none = { 0, 0 };
    const e_game_data *d = e_engine_world(e)->data;
    int ok, player;

    g_engine = e;
    ok = e_actors_init(e, &g_actors_config) && e_vehicles_init(e, &g_vehicles_config) &&
         e_ai_init(e, &g_ai_config) && e_ai_traffic_init(e, &g_traffic_config);
    E_ASSERT(ok);
    (void)ok;
    e_play_set_listener(e, g_on_event, NULL);

    g_s.debug = 0;
    g_s.cutscene = 0;
    g_s.frames = 0;
    g_s.next_scene = -1;
    e_follow_cam_init(&g_s.cam, &g_camera_config, d);

    /* The protagonist at the spawn point: persistent, and standing still
     * whenever it is not the player. */
    player = e_actor_spawn(e, G_ACTOR_PLAYER, d->spawn_pos[0], d->spawn_pos[2], d->spawn_yaw,
                           E_CTRL_NONE, E_ACTOR_PERSISTENT);
    E_ASSERT(player >= 0);
    g_set_player(player);   /* orbit offset 0, camera snapped behind */
    g_weapons_reset();
    g_hud_reset();
    g_weapon_give(player, G_WPN_PISTOL, G_WPN_START_PISTOL_AMMO);
    g_weapon_give(player, G_WPN_RIFLE, G_WPN_START_RIFLE_AMMO);
    g_weapon_arms(player)->weapon = G_WPN_NONE;   /* hands until SELECT */

    g_camera_follow(e, &none, 0);
    g_cutscene_intro(e);
}

void g_update(e_engine *e, const e_input *input, e_fx dt)
{
    e_input frame = *input;
    const e_input *in = &frame;
    e_actor *p;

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
        (!g_s.debug && (p->flags & E_ACTOR_DEAD) &&
         p->dead_time >= E_ACTOR_DEAD_TICKS(G_PLAYER_RESPAWN_TIME))) {
        g_spawn(e);
    }
    if (g_s.debug || (p->flags & E_ACTOR_DEAD)) {
        memset(&p->intent, 0, sizeof(p->intent));   /* input ignored */
    } else {
        p->intent = g_intent_from_input(in);
    }

    /* 3. Brains, characters, weapons, cars: everything moves. */
    e_play_update(e, dt, g_s.debug ? g_player_index() : -1, &g_hooks);

    /* 4. A door asked for another scene: go there now that nothing moves. */
    if (g_s.next_scene >= 0) {
        g_scene_switch(e, g_s.next_scene, g_s.next_spawn);
        g_s.next_scene = -1;
    }

    /* 5. Camera. */
    if (g_s.debug) {
        g_camera_fly(e, in, dt);
    } else {
        g_camera_follow(e, in, dt);
    }

    /* 6. Drawing. */
    e_play_draw(e);
    g_weapon_draw(e);
    g_hud_draw(e);
}
