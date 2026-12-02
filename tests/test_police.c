/*
 * test_police.c - the police of the demo (g_police.h) on the city: crimes and levels,
 * the officers that come, how the player loses them.
 */
#include "e_test.h"
#include "e_engine.h"

#include "city/data.c"
#include "game_unity.h"

#include <stdio.h>
#include <string.h>

#define FPS 24
#define DT E_FX_FRAC(1, FPS)

static void present_none(void *user, int y, int h, const e_color *pixels)
{
    (void)user; (void)y; (void)h; (void)pixels;
}

static void frame(e_engine *e, uint32_t pressed)
{
    e_input in;
    in.held = in.pressed = pressed;
    e_update(e, &in, DT);
    e_render(e, present_none, NULL);
}

static void run(e_engine *e, int frames)
{
    while (frames-- > 0) frame(e, 0);
}

static e_engine *start(int ai)
{
    e_engine *e = e_init(&g_game_data);
    e_ai_seed(e, 77);
    e_ai_set_enabled(e, ai);
    e_render(e, present_none, NULL);
    return e;
}

static int officers(e_engine *e)
{
    int i, n = 0;
    for (i = 0; i < e_actor_capacity(e); i++) {
        const e_actor *a = e_actor_get(e, i);
        n += (a->flags & (E_ACTOR_ACTIVE | G_POLICE_ON_DUTY)) ==
             (E_ACTOR_ACTIVE | G_POLICE_ON_DUTY);
    }
    return n;
}

static int bystander(e_engine *e, int type)
{
    const e_actor *p = g_player();
    int i = e_actor_spawn(e, type, p->body.x + E_FX(3), p->body.z, 0, E_CTRL_SCRIPT, 0);
    E_REQUIRE(i >= 0);
    return i;
}

E_TEST(crimes_raise_the_level)
{
    e_engine *e = start(0);
    const int police = g_actors_config.pools[G_POOL_POLICE].first;
    int i = bystander(e, G_ACTOR_PEDESTRIAN);
    E_CHECK_EQ_INT(g_police_wanted(), 0);
    /* What others do is not the player's. */
    (void)e_actor_damage(e, i, 10, -1);
    (void)e_actor_damage(e, i, 10, i);
    E_CHECK_EQ_INT(g_police_heat(), 0);
    e_actor_kill(e, i, g_player_index());           /* 25: no star on its own */
    E_CHECK_EQ_INT(g_police_wanted(), 0);
    i = bystander(e, police);
    e_actor_kill(e, i, g_player_index());           /* 85 */
    E_CHECK_EQ_INT(g_police_wanted(), 1);
    g_police_crime(G_CRIME_KILL_OFFICER);           /* 145 */
    g_police_crime(G_CRIME_KILL);                   /* 170 */
    E_CHECK_EQ_INT(g_police_wanted(), 2);
    for (i = 0; i < 80; i++) g_police_crime(G_CRIME_SHOT);
    E_CHECK_EQ_INT(g_police_wanted(), G_POLICE_MAX_LEVEL);
    e_actor_kill(e, g_player_index(), -1);
    E_CHECK_EQ_INT(g_police_wanted(), 0);
}

/* The heat cools down to the level's: crimes far apart bring no star. */
E_TEST(the_heat_cools)
{
    e_engine *e = start(0);
    int k;
    for (k = 0; k < 4; k++) {
        g_police_crime(G_CRIME_KILL);
        run(e, 10 * FPS);
        E_CHECK_EQ_INT(g_police_wanted(), 0);
    }
    E_CHECK_EQ_INT(g_police_heat(), 0);
    /* Never below the heat of the level it has. */
    g_police_set_wanted(1);
    g_police_crime(G_CRIME_KILL);
    run(e, 10 * FPS);
    E_CHECK_EQ_INT(g_police_wanted(), 1);
    E_CHECK_EQ_INT(g_police_heat(), 60);
}

E_TEST(the_level_is_set_from_outside)
{
    e_engine *e = start(0);
    run(e, 2);
    g_police_set_wanted(99);
    E_CHECK_EQ_INT(g_police_wanted(), G_POLICE_MAX_LEVEL);
    g_police_set_wanted(-4);
    E_CHECK_EQ_INT(g_police_wanted(), 0);
    e_logic_send(e, 0, DATA_IN_SET_WANTED, 2, 0);
    run(e, 2);
    /* The city of the tests may have no entity: then there is no message. */
    E_CHECK_EQ_INT(g_police_wanted(), e_logic_get_data(e) != NULL ? 2 : 0);
}

E_TEST(stealing_a_car_is_a_crime_and_taking_a_parked_one_is_not)
{
    e_engine *e = start(0);
    const e_actor *p = g_player();
    int vi = e_vehicle_spawn(e, G_VEHICLE_CAR, p->body.x + E_FX(2), p->body.z, 0, 0), d;
    E_REQUIRE(e_vehicle_try_enter(e, g_player_index()) == vi);
    run(e, 1);
    E_CHECK_EQ_INT(g_police_wanted(), 0);
    e_vehicle_exit(e, vi);
    run(e, 1);
    d = e_actor_spawn(e, G_ACTOR_PEDESTRIAN, p->body.x + E_FX(1), p->body.z, 0, E_CTRL_AI, 0);
    E_REQUIRE(e_vehicle_try_enter(e, d) == vi);
    run(e, 1);
    E_CHECK_EQ_INT(g_police_heat(), 0);
    E_REQUIRE(e_vehicle_try_enter(e, g_player_index()) == vi);
    E_CHECK_EQ_INT(g_police_heat(), 10);
    E_CHECK_EQ_INT(g_police_wanted(), 0);
}

/* They come, they attack, and never take the slots kept free. */
E_TEST(officers_come_and_attack)
{
    e_engine *e = start(1);
    const e_actor *p = g_player();
    int f, most = 0, cars = 0, i, first_hit = -1;
    run(e, 10 * FPS);       /* the pools fill */
    E_CHECK_EQ_INT(officers(e), 0);
    for (f = 0; f < 60 * FPS; f++) {
        if (g_police_wanted() < G_POLICE_MAX_LEVEL && first_hit < 0) {
            g_police_set_wanted(G_POLICE_MAX_LEVEL);
        }
        frame(e, 0);
        E_REQUIRE(e_actor_count(e) <= G_MAX_CHARACTERS - G_AI_FREE_CHARS);
        E_REQUIRE(e_vehicle_count(e) <= G_MAX_VEHICLES - G_AI_FREE_VEHICLES);
        most = officers(e) > most ? officers(e) : most;
        E_CHECK(officers(e) <= 2);
        for (i = 0; i < e_actor_capacity(e); i++) {
            const e_actor *a = e_actor_get(e, i);
            if ((a->flags & G_POLICE_ON_DUTY) && (a->flags & E_ACTOR_IN_VEHICLE)) cars = 1;
        }
        if (first_hit < 0 && p->health < G_CHAR_MAX_HEALTH) first_hit = f;
    }
    printf("  at most %d officers, by car: %d, the player hit after %.1f s\n", most, cars,
           first_hit / (double)FPS);
    E_CHECK(most >= 2);
    E_CHECK(cars);
    E_CHECK(first_hit >= 0);
    E_CHECK_EQ_INT(g_police_wanted(), 0);       /* the player died */
    E_CHECK_EQ_INT(officers(e), 0);
}

/* Out of sight: no new officer after a while, then the level falls to 0. */
E_TEST(the_level_falls_out_of_sight)
{
    e_engine *e = start(0);     /* nobody can come */
    int f, level = 2, at[3] = { -1, -1, -1 };
    g_police_set_wanted(2);
    for (f = 0; f < 60 * FPS && level > 0; f++) {
        frame(e, 0);
        if (g_police_wanted() < level) at[level = g_police_wanted()] = f;
    }
    printf("  level 1 after %.1f s, 0 after %.1f s\n", at[1] / (double)FPS, at[0] / (double)FPS);
    E_CHECK(at[1] >= 12 * FPS - 1 && at[1] <= 13 * FPS);
    E_CHECK(at[0] >= 24 * FPS - 2 && at[0] <= 26 * FPS);
    /* A crime in the meantime starts the time again. */
    g_police_set_wanted(1);
    run(e, 8 * FPS);
    g_police_crime(G_CRIME_SHOT);
    run(e, 8 * FPS);
    E_CHECK_EQ_INT(g_police_wanted(), 1);
}

/* An officer that sees the player keeps the level up. */
E_TEST(an_officer_in_sight_keeps_the_level)
{
    e_engine *e = start(0);
    int i = bystander(e, g_actors_config.pools[G_POOL_POLICE].first);
    e_actor_get(e, i)->flags |= G_POLICE_ON_DUTY;
    g_police_set_wanted(1);
    run(e, 30 * FPS);
    E_CHECK_EQ_INT(g_police_wanted(), 1);
    /* At level 0 it is off duty and belongs to the spawner, its hands empty. */
    e_actor_get(e, i)->flags |= E_ACTOR_PERSISTENT;
    g_weapon_give(i, G_WPN_PISTOL, 10);
    g_police_set_wanted(0);
    run(e, FPS);
    E_CHECK_EQ_INT(officers(e), 0);
    E_CHECK(e_actor_can_despawn(e_actor_get(e, i)));
    E_CHECK_EQ_INT(g_weapon_arms(i)->weapon, G_WPN_NONE);
}

/* A dead officer, and the car one got out of, do not keep their slots. */
E_TEST(nothing_of_the_police_stays_for_ever)
{
    e_engine *e = start(0);
    const e_actor *p = g_player();
    const int police = g_actors_config.pools[G_POOL_POLICE].first;
    int vi, i = bystander(e, police), j;
    e_actor_get(e, i)->flags |= G_POLICE_ON_DUTY | E_ACTOR_PERSISTENT;
    g_police_set_wanted(1);
    e_actor_kill(e, i, -1);
    run(e, FPS);
    E_CHECK(e_actor_can_despawn(e_actor_get(e, i)));
    vi = e_vehicle_spawn(e, g_vehicles_config.pools[G_POOL_POLICE_CAR].first,
                         p->body.x + E_FX(8), p->body.z, 0, E_VEHICLE_PERSISTENT);
    j = e_actor_spawn(e, police, p->body.x + E_FX(8), p->body.z, 0, E_CTRL_AI,
                      E_ACTOR_PERSISTENT | G_POLICE_ON_DUTY);
    E_REQUIRE(e_vehicle_try_enter(e, j) == vi);
    e_vehicle_exit(e, vi);
    E_CHECK(!(e_vehicle_get(e, vi)->flags & E_VEHICLE_PERSISTENT));
}
