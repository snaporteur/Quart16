/*
 * test_features.c - what the entities of a scene can do besides moving around, on the
 * map `features` (tests/assets): actors that attack, items to take.
 */
#include "e_test.h"
#include "e_engine.h"

#include "features/data.c"
#include "game_unity.h"

#include <string.h>

#define FPS 30
#define THUG   DATA_ENT_FEATURES_THUG
#define VICTIM DATA_ENT_FEATURES_VICTIM

static void step(e_engine *e, uint32_t held, uint32_t pressed)
{
    e_input in;
    in.held = held | pressed;
    in.pressed = pressed;
    e_update(e, &in, E_FX_FRAC(1, FPS));
}

static void steps(e_engine *e, int n)
{
    while (n-- > 0) step(e, 0, 0);
}

static e_engine *game(void)
{
    e_engine *e = e_init(&g_game_data);
    steps(e, 2);
    return e;
}

/* The actor of a spawner, told to come. */
static int bring(e_engine *e, int ent)
{
    e_logic_send(e, ent, E_IN_SPAWN, 0, 0);
    steps(e, 2);
    E_REQUIRE(e_play_spawned(e, ent) >= 0);
    return e_play_spawned(e, ent);
}

static e_fx distance(const e_actor *a, const e_actor *b)
{
    return e_vec2_length(e_v2(a->body.x - b->body.x, a->body.z - b->body.z));
}

/* ------------------------------------------------------------------------- */
/* Attacks                                                                   */
/* ------------------------------------------------------------------------- */

E_TEST(a_spawner_arms_its_actor)
{
    e_engine *e = game();
    int i = bring(e, THUG);
    E_CHECK_EQ_INT(g_weapon_arms(i)->weapon, G_WPN_PISTOL);
    E_CHECK_EQ_INT(g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1], 90);
    i = bring(e, VICTIM);
    E_CHECK_EQ_INT(g_weapon_arms(i)->weapon, G_WPN_NONE);
}

/* It goes round the wall, stops in reach, and the player dies. */
E_TEST(an_attacker_comes_into_sight_and_kills_the_player)
{
    e_engine *e = game();
    const e_actor *p = g_player(), *a;
    int i = bring(e, THUG), k, seen = 0;
    a = e_actor_get(e, i);
    g_place(e, E_FX(6), E_FX(8), 0);    /* the wall is between them */
    e_logic_send(e, THUG, E_IN_ATTACK, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(e_ai_order_kind(e, i), E_AI_ORDER_ATTACK);
    E_CHECK_EQ_INT(e_ai_order_target(e, i), g_player_index());
    for (k = 0; k < 40 * FPS && e_actor_alive(p); k++) {
        int shots = g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1];
        step(e, 0, 0);
        if (g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1] != shots) {
            /* It shoots at what it sees, standing. */
            if (!seen) printf("  first shot after %.1f s at %.1f m\n", k / (double)FPS,
                              distance(a, p) / 65536.0);
            seen = 1;
            E_CHECK_EQ_INT(a->intent.move, 0);
            E_CHECK(distance(a, p) <= E_FX(20));
        }
    }
    printf("  the player died after %.1f s\n", k / (double)FPS);
    E_CHECK(seen);
    E_CHECK(!e_actor_alive(p));
    steps(e, 15);
    /* Then it stops and tells. */
    E_CHECK_EQ_INT(e_ai_order_kind(e, i), E_AI_ORDER_STAY);
    E_CHECK_EQ_INT(*e_logic_value(e, DATA_ENT_FEATURES_KILLED), 1);
    E_CHECK_EQ_INT(a->intent.buttons, 0);
}

/* It only hits who it attacks, even past somebody nearer. */
E_TEST(an_attacker_hits_its_target_only)
{
    e_engine *e = game();
    const e_actor *p = g_player(), *v;
    int i = bring(e, THUG), j = bring(e, VICTIM), k;
    e_actor *a = e_actor_get(e, i);
    v = e_actor_get(e, j);
    /* The player stands on the line between both. */
    e_actor_place(e, a, E_FX(26), E_FX(8), E_ANGLE_HALF);
    e_actor_place(e, e_actor_get(e, j), E_FX(26), E_FX(20), 0);
    g_place(e, E_FX(26), E_FX(14), 0);
    e_logic_send(e, THUG, E_IN_ATTACK, VICTIM, 0);
    for (k = 0; k < 60 * FPS && e_actor_alive(v); k++) step(e, 0, 0);
    E_CHECK(!e_actor_alive(v));
    E_CHECK_EQ_INT(v->last_attacker, i);
    E_CHECK_EQ_INT(p->health, G_CHAR_MAX_HEALTH);
    steps(e, 15);
    E_CHECK_EQ_INT(*e_logic_value(e, DATA_ENT_FEATURES_KILLED), 1);
}

/* Shots do not frighten it, and it holds its fire on who gets into a car. */
E_TEST(an_attacker_waits_for_who_drives)
{
    e_engine *e = game();
    const e_actor *p = g_player();
    int i = bring(e, THUG), vi, k, ammo;
    g_place(e, E_FX(24), E_FX(20), 0);
    vi = e_vehicle_spawn(e, G_VEHICLE_CAR, E_FX(26), E_FX(20), 0, E_VEHICLE_PERSISTENT);
    e_logic_send(e, THUG, E_IN_ATTACK, 0, 0);
    for (k = 0; k < 10 * FPS && p->health == G_CHAR_MAX_HEALTH; k++) step(e, 0, 0);
    E_CHECK(p->health < G_CHAR_MAX_HEALTH);
    e_ai_alert(e, E_FX(24), E_FX(9), E_FX(20));
    steps(e, 2);
    E_CHECK(e_actor_get(e, i)->brain.mode == E_AI_WALK_ORDER);
    step(e, 0, G_BTN_USE);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    steps(e, 2);
    ammo = g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1];
    steps(e, 5 * FPS);
    E_CHECK_EQ_INT(g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1], ammo);
    E_CHECK(distance(e_actor_get(e, i), p) < E_FX(6));
    e_vehicle_exit(e, vi);
    steps(e, 3 * FPS);
    E_CHECK(g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1] < ammo);
}

/* Without rounds it goes on following; whoever takes the slot of its target is safe. */
E_TEST(an_attack_that_cannot_go_on)
{
    e_engine *e = game();
    int i = bring(e, THUG), j = bring(e, VICTIM), k;
    g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1] = 1;
    e_logic_send(e, THUG, E_IN_ATTACK, VICTIM, 0);
    for (k = 0; k < 20 * FPS && g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1] > 0; k++) step(e, 0, 0);
    E_CHECK_EQ_INT(g_weapon_arms(i)->ammo[G_WPN_PISTOL - 1], 0);
    steps(e, 10 * FPS);
    E_CHECK_EQ_INT(e_ai_order_kind(e, i), E_AI_ORDER_ATTACK);
    E_CHECK(distance(e_actor_get(e, i), e_actor_get(e, j)) < E_FX(4));
    e_logic_send(e, VICTIM, E_IN_REMOVE, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(bring(e, VICTIM), j);
    g_weapon_give(i, G_WPN_PISTOL, 50);
    steps(e, 2 * FPS);
    E_CHECK_EQ_INT(e_ai_order_state(e, i), E_AI_ORDER_FAILED);
    E_CHECK_EQ_INT(e_actor_get(e, j)->health, G_CHAR_MAX_HEALTH);
    /* Nothing to attack: no order. */
    E_CHECK(!e_ai_order(e, i, E_AI_ORDER_ATTACK, 0, 0, i, 0));
    E_CHECK(!e_ai_order(e, i, E_AI_ORDER_ATTACK, 0, 0, -1, 0));
}

/* ------------------------------------------------------------------------- */
/* Items                                                                     */
/* ------------------------------------------------------------------------- */

static int taken(e_engine *e)
{
    return (int)*e_logic_value(e, DATA_ENT_FEATURES_TAKEN);
}

static int shown(e_engine *e, int ent)
{
    return !(e_logic_state(e, ent) & E_ENTS_HIDDEN);
}

/* The owner's way to give the first weapons: items under the player's spawn. */
E_TEST(an_item_under_the_spawn_is_taken_at_the_start)
{
    e_engine *e = e_init(&g_game_data);
    const g_arms *a = g_weapon_arms(g_player_index());
    E_CHECK_EQ_INT(a->ammo[0], 0);
    steps(e, 1);
    E_CHECK_EQ_INT(a->weapon, G_WPN_PISTOL);
    E_CHECK_EQ_INT(a->ammo[0], 24);
    E_CHECK_EQ_INT(a->ammo[1], 0);
    E_CHECK_EQ_INT(taken(e), 1);
    E_CHECK(!shown(e, DATA_ENT_FEATURES_ITEM_PISTOL));
    E_CHECK(shown(e, DATA_ENT_FEATURES_ITEM_RIFLE));
    /* Once: it does not come back. */
    steps(e, 5 * FPS);
    E_CHECK_EQ_INT(a->ammo[0], 24);
    E_CHECK_EQ_INT(taken(e), 1);
}

E_TEST(an_item_comes_back_after_its_delay)
{
    e_engine *e = game();
    const g_arms *a = g_weapon_arms(g_player_index());
    int k;
    for (k = 0; k < 3 * FPS && a->ammo[1] == 0; k++) step(e, E_BTN_UP, 0);   /* walks over it */
    E_CHECK_EQ_INT(a->ammo[1], 40);
    E_CHECK_EQ_INT(a->weapon, G_WPN_PISTOL);    /* the one in hand stays */
    E_CHECK_EQ_INT(taken(e), 11);
    g_place(e, E_FX(28), E_FX(28), 0);
    steps(e, FPS);
    E_CHECK(!shown(e, DATA_ENT_FEATURES_ITEM_RIFLE));
    steps(e, FPS + 2);
    E_CHECK(shown(e, DATA_ENT_FEATURES_ITEM_RIFLE));
    g_place(e, E_FX(8), E_FX(20), 0);   /* teleported onto it */
    steps(e, 1);
    E_CHECK_EQ_INT(a->ammo[1], 80);
    /* The weapons stay after a death, as before. */
    e_actor_kill(e, g_player_index(), -1);
    steps(e, 4 * FPS);
    E_CHECK(e_actor_alive(g_player()));
    E_CHECK_EQ_INT(a->ammo[0], 24);
}

E_TEST(items_give_health_or_only_fire)
{
    e_engine *e = game();
    e_actor *p = g_player();
    (void)e_actor_damage(e, g_player_index(), 50, -1);
    g_place(e, E_FX(4), E_FX(24), 0);
    steps(e, 2);
    E_CHECK_EQ_INT(p->health, G_CHAR_MAX_HEALTH - 10);
    E_CHECK_EQ_INT(taken(e), 101);
    g_place(e, E_FX_FRAC(11, 2), E_FX(28), 0);  /* within its radius, 1.5 m away */
    steps(e, 2);
    E_CHECK_EQ_INT(taken(e), 1101);
    E_CHECK_EQ_INT(p->health, G_CHAR_MAX_HEALTH - 10);
    /* Out of reach above the head; disabled. */
    g_place(e, E_FX(4), E_FX(20), 0);
    steps(e, 2);
    E_CHECK(shown(e, DATA_ENT_FEATURES_ITEM_HIGH));
    g_place(e, E_FX(28), E_FX(4), 0);
    steps(e, 2);
    E_CHECK(shown(e, DATA_ENT_FEATURES_ITEM_OFF));
    e_logic_send(e, DATA_ENT_FEATURES_ITEM_OFF, E_IN_ENABLE, 0, 0);
    steps(e, 2);
    E_CHECK(!shown(e, DATA_ENT_FEATURES_ITEM_OFF));
    /* One with `reset` is back when its scene is entered, the others are not. */
    E_CHECK(g_scene_switch(e, DATA_SCENE_FEATURES, DATA_SPAWN_FEATURES_ELSEWHERE));
    steps(e, 1);
    E_CHECK(shown(e, DATA_ENT_FEATURES_ITEM_PLAIN));
    E_CHECK(!shown(e, DATA_ENT_FEATURES_ITEM_HEALTH));
}

/* Nor a dead player, nor one that drives, nor anybody else takes anything. */
E_TEST(only_a_living_player_on_foot_takes_items)
{
    e_engine *e = game();
    const e_actor *p = g_player();
    int vi = e_vehicle_spawn(e, G_VEHICLE_CAR, E_FX(8), E_FX(20), 0, E_VEHICLE_PERSISTENT), i;
    g_place(e, E_FX_FRAC(13, 2), E_FX(20), 0);
    E_REQUIRE(e_vehicle_try_enter(e, g_player_index()) == vi);
    steps(e, 5);
    E_CHECK_EQ_INT(g_weapon_arms(g_player_index())->ammo[1], 0);
    e_vehicle_exit(e, vi);
    e_vehicle_remove(e, vi);
    e_actor_kill(e, g_player_index(), -1);
    e_actor_place(e, e_actor_get(e, g_player_index()), E_FX(8), E_FX(20), 0);
    steps(e, 5);
    E_CHECK(!e_actor_alive(p));
    E_CHECK_EQ_INT(g_weapon_arms(g_player_index())->ammo[1], 0);
    i = e_actor_spawn(e, G_ACTOR_PEDESTRIAN, E_FX(8), E_FX(20), 0, E_CTRL_SCRIPT, 0);
    steps(e, 5);
    E_CHECK_EQ_INT(g_weapon_arms(i)->ammo[1], 0);
    E_CHECK(shown(e, DATA_ENT_FEATURES_ITEM_RIFLE));
}

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    (void)user; (void)y; (void)h; (void)pixels;
}

static unsigned drawn(e_engine *e)
{
    e_camera *cam = e_engine_camera(e);
    cam->pos = e_v3(E_FX(16), E_FX(6), E_FX(30));
    e_camera_look_at(cam, e_v3(E_FX(8), 0, E_FX(22)));
    e_render(e, present_band, NULL);
    e_render(e, present_band, NULL);    /* without the dynamic objects of the first */
    return (unsigned)e_get_stats(e)->instances_drawn;
}

E_TEST(a_taken_item_is_not_drawn)
{
    e_engine *e = game();
    unsigned before = drawn(e);
    g_place(e, E_FX(8), E_FX(20), 0);
    steps(e, 2);
    E_CHECK_EQ_INT(drawn(e), before - 1);
}

/* The wanted level is told to the entities. */
E_TEST(gamestates_read_and_set_the_wanted_level)
{
    e_engine *e = game();
    e_logic_send(e, 0, DATA_IN_SET_WANTED, 2, 0);
    steps(e, 3);
    E_CHECK_EQ_INT(g_police_wanted(), 2);
    E_CHECK_EQ_INT(*e_logic_value(e, DATA_ENT_FEATURES_LEVEL), 2);
    e_actor_kill(e, g_player_index(), -1);
    steps(e, 3);
    E_CHECK_EQ_INT(*e_logic_value(e, DATA_ENT_FEATURES_LEVEL), 0);
}
