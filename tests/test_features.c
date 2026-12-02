/*
 * test_features.c - what the entities of a scene can do besides moving around, on the
 * map `features` (tests/assets): actors that attack, items to take, doors.
 */
#include "e_test.h"
#include "e_engine.h"

#include "features/data.c"
#include "game_unity.h"

#include <string.h>
#include <time.h>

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

/* ------------------------------------------------------------------------- */
/* Doors                                                                     */
/* ------------------------------------------------------------------------- */

#define SLIDE DATA_ENT_FEATURES_SLIDE
#define SWING DATA_ENT_FEATURES_SWING
#define GATE  DATA_ENT_FEATURES_GATE

static int32_t counter(e_engine *e, int ent)
{
    return *e_logic_value(e, ent);
}

/* A ray across the leaf of the sliding door, shut (x 14..16, z 20). */
static int slide_blocks(e_engine *e)
{
    return e_world_raycast(e_engine_world(e), e_v3(E_FX(15), E_FX(1), E_FX(19)),
                           e_v3(E_FX(15), E_FX(1), E_FX(21)), NULL);
}

E_TEST(a_door_opens_and_closes_and_says_so)
{
    e_engine *e = game();
    const e_ent_move *m;
    E_CHECK(slide_blocks(e));
    E_CHECK(e_world_move_of(e_engine_world(e), SLIDE + 1) == NULL);
    e_logic_send(e, SLIDE, E_IN_OPEN, 0, 0);
    steps(e, 2);
    E_CHECK(!slide_blocks(e));          /* not solid while it moves */
    steps(e, FPS);                      /* 2 m at 2 m/s */
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_OPENED), 1);
    m = e_world_move_of(e_engine_world(e), SLIDE + 1);
    E_REQUIRE(m != NULL);
    E_CHECK(e_fxabs(m->d.x - E_FX(2)) < E_FX_FRAC(1, 64));   /* yaw 0: x is east */
    E_CHECK_EQ_INT(m->d.z, 0);
    steps(e, 3 * FPS);                  /* no wait: it stays open */
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_CLOSED), 0);
    e_logic_send(e, SLIDE, E_IN_TOGGLE, 0, 0);   /* the door's own toggle */
    steps(e, FPS + 4);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_CLOSED), 1);
    E_CHECK(slide_blocks(e));
    E_CHECK(e_logic_live(e, SLIDE));    /* Toggle did not disable it */
    E_CHECK(e_world_move_of(e_engine_world(e), SLIDE + 1) == NULL);
}

E_TEST(a_door_waits_for_who_stands_in_it)
{
    e_engine *e = game();
    int i, k;
    e_logic_send(e, SLIDE, E_IN_OPEN, 0, 0);
    steps(e, FPS + 4);
    /* Somebody in the doorway: it does not shut on them. */
    i = e_actor_spawn(e, G_ACTOR_PEDESTRIAN, E_FX(15), E_FX(20), 0, E_CTRL_SCRIPT, 0);
    E_REQUIRE(i >= 0);
    e_logic_send(e, SLIDE, E_IN_CLOSE, 0, 0);
    steps(e, 3 * FPS);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_CLOSED), 0);
    E_CHECK(!slide_blocks(e));
    /* It walks out north; the door shuts behind it. */
    e_actor_get(e, i)->intent.move = E_FX_ONE;
    for (k = 0; k < 3 * FPS && counter(e, DATA_ENT_FEATURES_CLOSED) == 0; k++) step(e, 0, 0);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_CLOSED), 1);
    E_CHECK(e_actor_get(e, i)->body.z < E_FX(20));
    /* A car in the way holds it too. */
    e_actor_remove(e, i);
    e_logic_send(e, SLIDE, E_IN_OPEN, 0, 0);
    steps(e, FPS + 4);
    E_REQUIRE(e_vehicle_spawn(e, G_VEHICLE_CAR, E_FX(15), E_FX(20), E_ANGLE_QUARTER, 0) >= 0);
    e_logic_send(e, SLIDE, E_IN_CLOSE, 0, 0);
    steps(e, 2 * FPS);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_CLOSED), 1);
}

E_TEST(a_turning_door_is_used_and_shuts_after_its_wait)
{
    e_engine *e = game();
    const e_ent_move *m;
    int k;
    /* USE in its zone: the player stands south of the leaf (x 20..22, z 28), in its zone. */
    g_place(e, E_FX(21), E_FX(29), 0);
    steps(e, 1);
    step(e, 0, G_BTN_USE);
    for (k = 0; k < 2 * FPS && counter(e, DATA_ENT_FEATURES_OPENED) == 0; k++) step(e, 0, 0);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_OPENED), 10);
    E_CHECK(k >= FPS - 2 && k <= FPS + 2);     /* 90 degrees at 90 per second */
    m = e_world_move_of(e_engine_world(e), SWING + 1);
    E_REQUIRE(m != NULL);
    E_CHECK_EQ_INT((int16_t)m->yaw, -E_ANGLE_QUARTER);
    /* The player stands clear of the leaf: it shuts after 1 s and 1 s of motion. */
    g_place(e, E_FX(26), E_FX(30), 0);
    steps(e, 2 * FPS + 6);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_CLOSED), 10);
    /* Disabled: deaf. */
    e_logic_send(e, SWING, E_IN_DISABLE, 0, 0);
    e_logic_send(e, SWING, E_IN_OPEN, 0, 0);
    steps(e, 2 * FPS);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_OPENED), 10);
}

/* One that starts open is open, not solid, and drawn where it is open; `use: false`. */
E_TEST(a_door_starts_open)
{
    e_engine *e = game();
    const e_ent_move *m = e_world_move_of(e_engine_world(e), GATE + 1);
    E_REQUIRE(m != NULL);
    E_CHECK_EQ_INT(m->d.y, E_FX(3));
    E_CHECK(!e_world_raycast(e_engine_world(e), e_v3(E_FX(13), E_FX(1), E_FX(29)),
                             e_v3(E_FX(13), E_FX(1), E_FX(31)), NULL));
    g_place(e, E_FX(13), E_FX(31), 0);
    steps(e, 1);
    step(e, 0, G_BTN_USE);
    steps(e, 3 * FPS);
    E_CHECK(e_world_move_of(e_engine_world(e), GATE + 1) != NULL);
}

/* A door costs no dynamic object, and is drawn where it is. */
E_TEST(an_open_door_is_drawn_open)
{
    e_engine *e = game();
    unsigned shut, open;
    e_camera *cam = e_engine_camera(e);
    g_get_state()->debug = 1;           /* the camera stays where it is put */
    cam->pos = e_v3(E_FX(15), E_FX(2), E_FX(26));
    e_camera_look_at(cam, e_v3(E_FX(15), E_FX(1), E_FX(20)));
    steps(e, 1);
    e_render(e, present_band, NULL);
    shut = e_get_stats(e)->instances_drawn;
    e_logic_send(e, SLIDE, E_IN_OPEN, 0, 0);
    steps(e, 2 * FPS);
    cam->pos = e_v3(E_FX(15), E_FX(2), E_FX(26));
    e_camera_look_at(cam, e_v3(E_FX(15), E_FX(1), E_FX(20)));
    e_render(e, present_band, NULL);
    open = e_get_stats(e)->instances_drawn;
    E_CHECK_EQ_INT(open, shut);
    printf("  door heap: %u B for %u doors at most in a scene\n",
           (unsigned)(sizeof(e_ent_move) * 3), 3u);
}

/* Host time of a frame of the game with the three doors moving, against none. */
E_TEST(what_doors_cost_on_the_host)
{
    e_engine *e = game();
    clock_t t0;
    double still, moving;
    int k;
    g_place(e, E_FX(28), E_FX(28), 0);
    steps(e, 2);
    t0 = clock();
    for (k = 0; k < 2000; k++) { e_logic_update(e, E_FX_FRAC(1, FPS), NULL); }
    still = (double)(clock() - t0) / CLOCKS_PER_SEC / 2000;
    t0 = clock();
    for (k = 0; k < 2000; k++) {
        if (k % 40 == 0) {
            e_logic_send(e, SLIDE, E_IN_TOGGLE, 0, 0);
            e_logic_send(e, SWING, E_IN_TOGGLE, 0, 0);
            e_logic_send(e, GATE, E_IN_TOGGLE, 0, 0);
        }
        e_logic_update(e, E_FX_FRAC(1, FPS), NULL);
    }
    moving = (double)(clock() - t0) / CLOCKS_PER_SEC / 2000;
    printf("  host: e_logic_update %.2f us, %.2f us with 3 doors moving\n", still * 1e6,
           moving * 1e6);
    E_CHECK(moving < 0.001);
}

/* ------------------------------------------------------------------------- */
/* Zones for the player on foot, driving, or driving one car                 */
/* ------------------------------------------------------------------------- */

/* The player gets into the car of spawner `ent`, which is then put at (x, z):
 * not a teleport for the logic, so the zones there are touched. */
static void drive_car_of(e_engine *e, int ent, e_fx x, e_fx z)
{
    int vi = e_play_spawned(e, ent);
    e_vehicle *v;
    E_REQUIRE(vi >= 0);
    v = e_vehicle_get(e, vi);
    g_place(e, v->body.x, v->body.z + E_FX(2), 0);
    steps(e, 2);
    E_REQUIRE(e_vehicle_try_enter(e, g_player_index()) == vi);
    steps(e, 2);
    v->body.x = x;
    v->body.z = z;
    steps(e, 2);
}

E_TEST(zones_can_ask_for_the_player_on_foot_or_driving)
{
    e_engine *e = game();
    const e_actor *p = g_player();
    int k, vi;
    E_CHECK_EQ_INT(e_logic_key(e, DATA_ENT_FEATURES_ZONE_GOAL, E_KEY_TRIGGER_VEHICLE),
                   DATA_ENT_FEATURES_CAR_A);
    E_CHECK_EQ_INT(e_logic_key(e, DATA_ENT_FEATURES_ZONE_WALK, E_KEY_TRIGGER_ACTIVATOR),
                   E_ACTIVATOR_ON_FOOT);
    E_CHECK_EQ_INT(DATA_ACTIVATOR_IN_VEHICLE, E_ACTIVATOR_IN_VEHICLE);
    E_CHECK_EQ_INT(e_logic_key(e, DATA_ENT_FEATURES_ZONE_DRIVE, E_KEY_TRIGGER_VEHICLE), -1);
    E_CHECK(e_logic_state(e, DATA_ENT_FEATURES_GOAL) & E_ENTS_HIDDEN);
    e_logic_send(e, DATA_ENT_FEATURES_GOAL, E_IN_SHOW, 0, 0);   /* "bring the car here" */
    e_logic_send(e, DATA_ENT_FEATURES_CAR_A, E_IN_SPAWN, 0, 0);
    e_logic_send(e, DATA_ENT_FEATURES_CAR_B, E_IN_SPAWN, 0, 0);
    steps(e, 2);
    E_CHECK(!(e_logic_state(e, DATA_ENT_FEATURES_GOAL) & E_ENTS_HIDDEN));

    /* On foot: only the zone for walkers. */
    g_place(e, E_FX(28), E_FX(22), 0);
    for (k = 0; k < 3 * FPS && counter(e, DATA_ENT_FEATURES_WALKED) == 0; k++) {
        step(e, E_BTN_UP, 0);
    }
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_WALKED), 1);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_DROVE), 0);
    E_CHECK(p->body.z < E_FX(18));

    /* Another car: any driver will do, not the car that was asked for. */
    drive_car_of(e, DATA_ENT_FEATURES_CAR_B, E_FX(28), E_FX(16));
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_DROVE), 1);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_BROUGHT), 0);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_WALKED), 1);
    E_CHECK(e_logic_live(e, DATA_ENT_FEATURES_ZONE_GOAL));
    e_vehicle_exit(e, e_play_spawned(e, DATA_ENT_FEATURES_CAR_B));
    steps(e, 2);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_WALKED), 2); /* out of the car, in the zone */

    /* The car of car_a: the goal is reached, the marker goes. */
    vi = e_play_spawned(e, DATA_ENT_FEATURES_CAR_B);
    e_vehicle_get(e, vi)->body.x = E_FX(4);   /* back where it came from */
    e_vehicle_get(e, vi)->body.z = E_FX(12);
    drive_car_of(e, DATA_ENT_FEATURES_CAR_A, E_FX(28), E_FX(16));
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_BROUGHT), 1);
    E_CHECK_EQ_INT(counter(e, DATA_ENT_FEATURES_DROVE), 2);
    E_CHECK(e_logic_state(e, DATA_ENT_FEATURES_GOAL) & E_ENTS_HIDDEN);
    E_CHECK(!e_logic_live(e, DATA_ENT_FEATURES_ZONE_GOAL));
}
