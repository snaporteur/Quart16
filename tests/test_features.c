/*
 * test_features.c - what the entities of a scene can do besides moving around, on the
 * map `features` (tests/assets): actors that attack.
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
