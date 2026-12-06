/*
 * test_death.c - health, death, crushing by cars, alerts and respawn:
 * e_actor_damage / e_actor_kill / e_actor_revive,
 * the crushing of e_vehicle.c, e_ai_alert and the corpse rules of the
 * spawner, and the player's death and respawn in game.c.
 *
 * Runs on the small test map (generated small/data.c) with the whole game built
 * in (game_unity.h). The map: roads (height 0) at x 28..36 (north-south) and
 * z 28..36 (east-west); everything else is sidewalk or grass at 0.25 m;
 * buildings at x 8..16 z 8..16, x 44..50 z 12..18. The tests that check pool
 * indices or move characters themselves turn the AI off
 * (e_ai_set_enabled(e, 0)); the alert and corpse tests turn it on.
 * tests/test_death_city.c has the long run in the city and the pictures.
 * The drowning tests run on a copy of that map with a row of water (wet_data).
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"
#include "game_unity.h"

#include <math.h>
#include <stdio.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

#define DT E_FX_FRAC(1, 30)
#define FPS 30

#define YAW_NORTH 0
#define YAW_SOUTH E_ANGLE_HALF
#define YAW_EAST  E_ANGLE_3QUARTER

static uint32_t g_prev_held;

static void present_none(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    (void)y;
    (void)h;
    (void)pixels;
}

static void frame(e_engine *e, uint32_t held)
{
    e_input in;
    in.held = held;
    in.pressed = held & ~g_prev_held;
    g_prev_held = held;
    e_update(e, &in, DT);
    e_render(e, present_none, NULL);
}

static void run(e_engine *e, uint32_t held, int frames)
{
    int i;
    for (i = 0; i < frames; i++) frame(e, held);
}

static e_engine *start(int ai)
{
    e_engine *e;
    g_prev_held = 0;
    e = e_init(&g_game_data);
    e_ai_seed(e, 1234);
    e_ai_set_enabled(e, ai);
    arm_player();
    if (e != NULL) e_render(e, present_none, NULL);   /* active chunks */
    return e;
}

static e_intent intent(e_fx move, e_fx turn, unsigned buttons)
{
    e_intent it;
    memset(&it, 0, sizeof(it));
    it.move = move;
    it.turn = turn;
    it.buttons = (uint8_t)buttons;
    return it;
}

static int spawn(e_engine *e, double x, double z, e_angle heading, uint8_t ctrl)
{
    int i = e_actor_spawn(e, G_ACTOR_PLAYER, FX(x), FX(z), heading, ctrl, 0);
    E_REQUIRE(i >= 0);
    return i;
}

static e_vehicle *spawn_car(e_engine *e, double x, double z, e_angle heading, int *index)
{
    int i = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(x), FX(z), heading, 0);
    E_REQUIRE(i >= 0);
    if (index != NULL) *index = i;
    return e_vehicle_get(e, i);
}

/* A script character that gets into car vi (required to succeed). */
static int driver_for(e_engine *e, int vi)
{
    e_vehicle *v = e_vehicle_get(e, vi);
    int ci = e_actor_spawn(e, G_ACTOR_PLAYER, v->body.x, v->body.z, v->heading, E_CTRL_SCRIPT, 0);
    E_REQUIRE(ci >= 0);
    E_REQUIRE(e_vehicle_try_enter(e, ci) == vi);
    return ci;
}

static double dist_to(const e_actor *ch, double x, double z)
{
    double dx = TO_D(ch->body.x) - x, dz = TO_D(ch->body.z) - z;
    return sqrt(dx * dx + dz * dz);
}

/* Every invariant of the pools: driver <-> E_ACTOR_IN_VEHICLE both ways, no
 * corpse in a car, dead ones have 0 health. Returns the number of
 * violations. */
static int pool_errors(e_engine *e)
{
    int i, bad = 0;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const e_actor *ch = e_actor_get(e, i);
        if (!(ch->flags & E_ACTOR_ACTIVE)) continue;
        if (ch->flags & E_ACTOR_IN_VEHICLE) {
            const e_vehicle *v = e_vehicle_get(e, ch->vehicle);
            if (v == NULL || !(v->flags & E_VEHICLE_ACTIVE) || v->driver != i) bad++;
            if (ch->flags & E_ACTOR_DEAD) bad++;
        } else if (ch->vehicle != -1) {
            bad++;
        }
        if ((ch->flags & E_ACTOR_DEAD) && ch->health != 0) bad++;
        if (!(ch->flags & E_ACTOR_DEAD) && ch->health == 0) bad++;
    }
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        const e_vehicle *v = e_vehicle_get(e, i);
        const e_actor *d;
        if (!(v->flags & E_VEHICLE_ACTIVE)) continue;
        d = e_actor_get(e, v->driver);
        if (v->driver != -1 &&
            (d == NULL || !(d->flags & E_ACTOR_IN_VEHICLE) || d->vehicle != i)) bad++;
    }
    return bad;
}

/* ------------------------------------------------------------------------- */
/* Damage and kill                                                           */
/* ------------------------------------------------------------------------- */

E_TEST(damage_and_kill_bookkeeping)
{
    e_engine *e = start(0);
    e_actor *a, *b;
    int ia, ib;
    E_REQUIRE(e != NULL);
    ia = spawn(e, 20, 22, YAW_NORTH, E_CTRL_SCRIPT);
    ib = spawn(e, 22, 22, YAW_NORTH, E_CTRL_SCRIPT);
    a = e_actor_get(e, ia);
    b = e_actor_get(e, ib);
    E_CHECK_EQ_INT(a->health, G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(a->last_attacker, -1);
    E_CHECK(e_actor_alive(a));

    E_CHECK_EQ_INT(e_actor_damage(e, ia, 30, ib), 0);
    E_CHECK_EQ_INT(a->health, 70);
    E_CHECK_EQ_INT(a->last_attacker, ib);
    E_CHECK_EQ_INT(e_actor_damage(e, ia, 0, ib), 0);       /* ignored */
    E_CHECK_EQ_INT(e_actor_damage(e, ia, -5, ib), 0);
    E_CHECK_EQ_INT(a->health, 70);
    E_CHECK_EQ_INT(e_actor_damage(e, ia, 10, 99), 0);      /* unknown attacker */
    E_CHECK_EQ_INT(a->last_attacker, -1);
    E_CHECK_EQ_INT(e_actor_damage(e, -1, 10, ib), 0);      /* bad slots */
    E_CHECK_EQ_INT(e_actor_damage(e, G_MAX_CHARACTERS, 10, ib), 0);

    /* Exactly the health left kills; nothing below 0. */
    a->intent = intent(E_FX_ONE, E_FX_ONE, E_INTENT_RUN | G_INTENT_FIRE);
    a->speed = E_FX(3);
    a->dead_time = 77;
    E_CHECK_EQ_INT(e_actor_damage(e, ia, 60, ib), 1);
    E_CHECK(!e_actor_alive(a));
    E_CHECK(a->flags & E_ACTOR_DEAD);
    E_CHECK(a->flags & E_ACTOR_ACTIVE);
    E_CHECK_EQ_INT(a->health, 0);
    E_CHECK_EQ_INT(a->last_attacker, ib);
    E_CHECK_EQ_INT(a->speed, 0);
    E_CHECK_EQ_INT(a->dead_time, 0);
    E_CHECK_EQ_INT(a->intent.move, 0);
    E_CHECK_EQ_INT(a->intent.buttons, 0);
    /* A corpse takes no more damage and does not die twice. */
    E_CHECK_EQ_INT(e_actor_damage(e, ia, 50, -1), 0);
    e_actor_kill(e, ia, -1);
    E_CHECK_EQ_INT(a->last_attacker, ib);
    E_CHECK_EQ_INT(a->health, 0);

    /* A huge hit on b, keeps its weapons. */
    arms_of(b)->ammo[0] = 12;
    arms_of(b)->weapon = G_WPN_PISTOL;
    E_CHECK_EQ_INT(e_actor_damage(e, ib, 100000, -1), 1);
    E_CHECK_EQ_INT(b->health, 0);
    E_CHECK_EQ_INT(b->last_attacker, -1);
    E_CHECK_EQ_INT(arms_of(b)->ammo[0], 12);
    E_CHECK_EQ_INT(arms_of(b)->weapon, G_WPN_PISTOL);

    /* Revive: full health, the rest kept. */
    e_actor_revive(e, ib);
    E_CHECK(e_actor_alive(b));
    E_CHECK_EQ_INT(b->health, G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(b->last_attacker, -1);
    E_CHECK_EQ_INT(arms_of(b)->ammo[0], 12);
    e_actor_revive(e, ib);                     /* no-op on the living */
    E_CHECK_EQ_INT(b->health, G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(pool_errors(e), 0);
}

E_TEST(dead_time_counts_and_saturates)
{
    e_engine *e = start(0);
    e_actor *a;
    int ia, i;
    E_REQUIRE(e != NULL);
    ia = spawn(e, 20, 22, YAW_NORTH, E_CTRL_SCRIPT);
    a = e_actor_get(e, ia);
    e_actor_kill(e, ia, -1);
    /* 1 s at 24 fps (dt rounds down: 24 * 2730 / 1024 = 63.98 ticks). */
    for (i = 0; i < 24; i++) e_actors_tick(e, E_FX_FRAC(1, 24));
    E_CHECK(a->dead_time >= 63 && a->dead_time <= 64);
    /* 10 s at 30 fps in full frames: 640 ticks, exact on average. */
    a->dead_time = 0;
    run(e, 0, 10 * FPS);
    E_CHECK(a->dead_time >= 638 && a->dead_time <= 640);
    /* Saturates at 65535. */
    for (i = 0; i < 20; i++) e_actors_tick(e, E_FX(100));
    E_CHECK_EQ_INT(a->dead_time, UINT16_MAX);
    /* The living are not counted. */
    E_CHECK_EQ_INT(g_player()->dead_time, 0);
}

E_TEST(nothing_hurts_a_character_through_its_car)
{
    e_engine *e = start(0);
    int vi, di;
    e_vehicle *v = spawn_car(e, 32, 10, YAW_SOUTH, &vi);
    e_actor *d;
    E_REQUIRE(e != NULL);
    di = driver_for(e, vi);
    d = e_actor_get(e, di);
    E_CHECK_EQ_INT(e_actor_damage(e, di, 50, -1), 0);
    E_CHECK_EQ_INT(d->health, G_CHAR_MAX_HEALTH);
    E_CHECK(d->flags & E_ACTOR_IN_VEHICLE);

    /* e_actor_kill on a driver: thrown out dead, the car coasts on
     * without a driver and stops. */
    v->speed = E_FX(8);
    e_actor_kill(e, di, -1);
    E_CHECK(d->flags & E_ACTOR_DEAD);
    E_CHECK(!(d->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(d->vehicle, -1);
    E_CHECK_EQ_INT(v->driver, -1);
    E_CHECK(dist_to(d, TO_D(v->body.x), TO_D(v->body.z)) > 1.0);   /* beside it */
    E_CHECK_EQ_INT(pool_errors(e), 0);
    run(e, 0, 5 * FPS);
    E_CHECK_EQ_INT(v->speed, 0);
    /* A corpse cannot get in. */
    e_actor_place(e, d, v->body.x + FX(1.3), v->body.z, d->heading);
    E_CHECK_EQ_INT(e_vehicle_try_enter(e, di), -1);
    E_CHECK_EQ_INT(pool_errors(e), 0);
}

/* A corpse ignores its intent (and the player's input), falls to the
 * floor, and lies out of walls. */
E_TEST(corpse_ignores_intents_and_falls)
{
    e_engine *e = start(0);
    e_actor *a, *p = g_player();
    int ia;
    e_fx x0, z0;
    E_REQUIRE(e != NULL);
    ia = spawn(e, 22, 22, YAW_NORTH, E_CTRL_SCRIPT);
    a = e_actor_get(e, ia);
    a->body.y += FX(4);                         /* in the air */
    a->body.on_ground = 0;
    e_actor_kill(e, ia, -1);
    x0 = a->body.x;
    z0 = a->body.z;
    a->intent = intent(E_FX_ONE, E_FX_ONE, E_INTENT_JUMP | E_INTENT_USE | E_INTENT_RUN);
    run(e, 0, 2 * FPS);
    E_CHECK_EQ_INT(a->body.x, x0);
    E_CHECK_EQ_INT(a->body.z, z0);
    E_CHECK_EQ_INT(a->body.y, e_world_floor_under(e_engine_world(e), x0, z0, G_CHAR_HALF_W));
    E_CHECK(a->body.on_ground);
    E_CHECK_EQ_INT(a->heading, YAW_NORTH);

    /* Facing a building 1 m away: the body is turned to lie in the open. */
    {
        /* Building at x 8..16, z 8..16: stand at x 12, z 17, facing north. */
        int ib = spawn(e, 12, 17, YAW_NORTH, E_CTRL_SCRIPT);
        e_actor *b = e_actor_get(e, ib);
        e_actor_kill(e, ib, -1);
        E_CHECK_EQ_INT(b->heading, YAW_SOUTH);
    }

    /* The dead player does not walk with the input. */
    x0 = p->body.x;
    z0 = p->body.z;
    e_actor_kill(e, g_player_index(), -1);
    run(e, E_BTN_UP | E_BTN_LEFT | E_BTN_A, FPS);
    E_CHECK_EQ_INT(p->body.x, x0);
    E_CHECK_EQ_INT(p->body.z, z0);
}

/* ------------------------------------------------------------------------- */
/* Crushing                                                                  */
/* ------------------------------------------------------------------------- */

/* A car driving south at `speed` m/s (held by a throttle of speed / 14)
 * from z 8 at x 32 towards a pedestrian standing at (32.2, 20). Returns the
 * pedestrian's index; the car is *vp, its driver *dp. */
static int run_into(e_engine *e, double speed, e_vehicle **vp, int *dp)
{
    int vi, di, ip, i;
    e_vehicle *v = spawn_car(e, 32, 8, YAW_SOUTH, &vi);
    e_intent gas = intent(FX(speed / 14.0), 0, 0);
    di = driver_for(e, vi);
    ip = spawn(e, 32.2, 20, YAW_NORTH, E_CTRL_SCRIPT);
    v->speed = FX(speed);
    /* Long enough to reach it and drive on (24 m). */
    for (i = 0; i < (int)(24.0 / speed * FPS); i++) e_vehicle_step(e, v, &gas, DT);
    *vp = v;
    *dp = di;
    return ip;
}

E_TEST(car_at_10_ms_kills_a_pedestrian)
{
    e_engine *e = start(0);
    e_vehicle *v;
    e_actor *ped;
    int di, ip;
    E_REQUIRE(e != NULL);
    ip = run_into(e, 10, &v, &di);
    ped = e_actor_get(e, ip);
    E_CHECK(ped->flags & E_ACTOR_DEAD);
    E_CHECK_EQ_INT(ped->last_attacker, di);
    E_CHECK(v->body.z > FX(30));                /* drove over it, at speed */
    E_CHECK(v->speed > FX(9));
    /* The body was not pushed: it lies where it stood. */
    E_CHECK(dist_to(ped, 32.2, 20) < 0.01);
    E_CHECK(e_actor_alive(e_actor_get(e, di)));
    E_CHECK_EQ_INT(pool_errors(e), 0);
}

E_TEST(car_at_1_5_ms_only_pushes)
{
    e_engine *e = start(0);
    e_vehicle *v;
    e_actor *ped;
    int di, ip;
    E_REQUIRE(e != NULL);
    ip = run_into(e, 1.5, &v, &di);
    ped = e_actor_get(e, ip);
    E_CHECK(e_actor_alive(ped));
    E_CHECK_EQ_INT(ped->health, G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(ped->last_attacker, -1);
    E_CHECK(ped->body.x > FX(33));              /* shoved aside */
}

E_TEST(car_at_4_5_ms_hurts_and_pushes)
{
    e_engine *e = start(0);
    e_vehicle *v;
    e_actor *ped;
    int di, ip, want;
    E_REQUIRE(e != NULL);
    ip = run_into(e, 4.5, &v, &di);
    ped = e_actor_get(e, ip);
    want = G_CHAR_MAX_HEALTH - (int)(4.5 * G_VEH_CRUSH_DAMAGE);   /* hit once */
    printf("  4.5 m/s: health %d (expected about %d)\n", ped->health, want);
    E_CHECK(e_actor_alive(ped));
    E_CHECK(ped->health >= want - 2 && ped->health <= want + 2);
    E_CHECK_EQ_INT(ped->last_attacker, di);
    E_CHECK(ped->body.x > FX(33));
}

/* Without a driver the attacker is -1; reversing hits with the back. */
E_TEST(driverless_and_reversing_cars)
{
    e_engine *e = start(0);
    e_vehicle *v;
    e_actor *ped;
    int ip, i;
    static const e_intent none = { 0, 0, 0, 0 };
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 32, 8, YAW_SOUTH, NULL);
    ip = spawn(e, 32, 16, YAW_NORTH, E_CTRL_SCRIPT);
    ped = e_actor_get(e, ip);
    v->speed = E_FX(9);
    for (i = 0; i < FPS; i++) e_vehicle_step(e, v, &none, DT);
    E_CHECK(ped->flags & E_ACTOR_DEAD);
    E_CHECK_EQ_INT(ped->last_attacker, -1);

    /* Reversing north at 4 m/s into someone behind: hurt, not killed. */
    v = spawn_car(e, 32, 50, YAW_SOUTH, NULL);
    ip = spawn(e, 32, 44, YAW_NORTH, E_CTRL_SCRIPT);
    ped = e_actor_get(e, ip);
    {
        e_intent back = intent(-E_FX_ONE, 0, 0);
        v->speed = -G_VEH_MAX_REVERSE;
        for (i = 0; i < FPS; i++) e_vehicle_step(e, v, &back, DT);
    }
    E_CHECK(e_actor_alive(ped));
    E_CHECK(ped->health < G_CHAR_MAX_HEALTH);

    /* A pedestrian running away at 7.2 m/s from a car at 9 m/s: an impact
     * of 1.8 m/s, only pushed. */
    v = spawn_car(e, 32, 8, YAW_SOUTH, NULL);
    ip = spawn(e, 32, 14.5, YAW_SOUTH, E_CTRL_SCRIPT);
    ped = e_actor_get(e, ip);
    ped->speed = FX(7.2);
    v->speed = E_FX(9);
    e_vehicle_step(e, v, &none, E_FX_FRAC(1, 10));
    E_CHECK_EQ_INT(ped->health, G_CHAR_MAX_HEALTH);
}

/* The driver is never run over by its own car, whatever it does, nor a
 * character that gets into a moving car in front of it. */
E_TEST(driver_is_never_crushed_by_its_own_car)
{
    e_engine *e = start(0);
    e_actor *p = g_player();
    e_vehicle *v;
    int vi, f, ic;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, TO_D(p->body.x) + 2.2, TO_D(p->body.z), YAW_SOUTH, &vi);
    run(e, G_BTN_USE, 1);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    for (f = 0; f < 20 * FPS; f++) {
        uint32_t held = (f / FPS) % 4 == 3 ? E_BTN_DOWN : E_BTN_UP;
        if ((f / 15) % 3 == 0) held |= E_BTN_LEFT;
        frame(e, f == 0 ? 0 : held);
        E_REQUIRE(e_actor_alive(p));
    }
    E_CHECK_EQ_INT(p->health, G_CHAR_MAX_HEALTH);
    /* Leave at speed: the ex-driver beside the rolling car is not hit. */
    v->speed = E_FX(10);
    run(e, G_BTN_USE, 1);
    run(e, 0, 2 * FPS);
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(p->health, G_CHAR_MAX_HEALTH);

    /* A script character 0.6 m ahead of a car rolling at 8 m/s presses USE:
     * it gets in before the car moves (frame order), unhurt. */
    v = spawn_car(e, 32, 8, YAW_SOUTH, &vi);
    ic = spawn(e, 32, 8 + 2.1 + 0.25 + 0.6, YAW_NORTH, E_CTRL_SCRIPT);
    v->speed = E_FX(8);
    e_actor_get(e, ic)->intent = intent(0, 0, E_INTENT_USE);
    frame(e, 0);
    E_CHECK(e_actor_get(e, ic)->flags & E_ACTOR_IN_VEHICLE);
    E_CHECK_EQ_INT(e_actor_get(e, ic)->health, G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(pool_errors(e), 0);
}

/* ------------------------------------------------------------------------- */
/* Alerts and the AI                                                         */
/* ------------------------------------------------------------------------- */

E_TEST(alert_makes_near_pedestrians_flee)
{
    e_engine *e = start(0);
    int in, ifar, idead, f;
    e_actor *near_, *far_, *dead;
    double d0;
    E_REQUIRE(e != NULL);
    /* Sidewalk cells east of the north-south road (x 36..). */
    in = spawn(e, 39, 21, YAW_NORTH, E_CTRL_AI);
    ifar = spawn(e, 39, 45, YAW_NORTH, E_CTRL_AI);
    idead = spawn(e, 41, 21, YAW_NORTH, E_CTRL_AI);
    near_ = e_actor_get(e, in);
    far_ = e_actor_get(e, ifar);
    dead = e_actor_get(e, idead);
    E_REQUIRE(e_ai_walkable(e, 19, 10));
    e_actor_kill(e, idead, -1);   /* itself an alarm; reset below */
    memset(&near_->brain, 0, sizeof(near_->brain));
    memset(&dead->brain, 0, sizeof(dead->brain));

    e_ai_alert(e, FX(39), FX(17), FX(10));
    E_CHECK_EQ_INT(near_->brain.mode, E_AI_WALK_FLEE);
    E_CHECK(near_->brain.arg & E_AI_ALERTED);
    E_CHECK(near_->brain.arg & E_AI_URGENT);
    E_CHECK_EQ_INT(far_->brain.mode, E_AI_WALK_NEW);   /* 28 m away */
    E_CHECK_EQ_INT(dead->brain.mode, 0);              /* corpses never flee */

    /* With the AI on, the near one runs away from the danger (south), the
     * far one walks, the corpse never thinks. It faces the danger: about
     * 1 s to turn round, then it runs. */
    e_ai_set_enabled(e, 1);
    d0 = dist_to(near_, 39, 17);
    for (f = 0; f < 2 * FPS; f++) {
        frame(e, 0);
        E_CHECK_EQ_INT(dead->intent.move, 0);
        E_CHECK_EQ_INT(dead->brain.mode, 0);
    }
    printf("  fled from %.1f m to %.1f m in 2 s\n", d0, dist_to(near_, 39, 17));
    E_CHECK(dist_to(near_, 39, 17) > d0 + 3.0);
    E_CHECK_EQ_INT(near_->brain.mode, E_AI_WALK_FLEE);   /* still running away */
    E_CHECK(far_->brain.mode != E_AI_WALK_FLEE);
    /* Calms down after G_AI_ALERT_FLEE_TIME (and the 3 s of a threat). */
    run(e, 0, 7 * FPS);
    E_CHECK(near_->brain.mode != E_AI_WALK_FLEE);
    e_ai_set_enabled(e, 0);
}

E_TEST(a_death_alarms_and_a_hit_alarms)
{
    e_engine *e = start(0);
    int ia, ib, ic;
    e_vehicle *v;
    E_REQUIRE(e != NULL);
    ia = spawn(e, 39, 21, YAW_NORTH, E_CTRL_AI);
    ib = spawn(e, 37, 21, YAW_NORTH, E_CTRL_AI);
    e_actor_kill(e, ia, -1);
    E_CHECK_EQ_INT(e_actor_get(e, ib)->brain.mode, E_AI_WALK_FLEE);
    E_CHECK_EQ_INT(e_actor_get(e, ib)->brain.target_x, e_actor_get(e, ia)->body.x);

    /* A pedestrian hurt (not killed) by a car alarms the others. */
    memset(&e_actor_get(e, ib)->brain, 0, sizeof(e_actor_brain));
    ic = spawn(e, 32, 20, YAW_NORTH, E_CTRL_SCRIPT);
    v = spawn_car(e, 32, 8, YAW_SOUTH, NULL);
    v->speed = FX(4.5);
    {
        e_intent gas = intent(FX(4.5 / 14.0), 0, 0);
        int i;
        for (i = 0; i < 3 * FPS; i++) e_vehicle_step(e, v, &gas, DT);
    }
    E_CHECK(e_actor_alive(e_actor_get(e, ic)));
    E_CHECK(e_actor_get(e, ic)->health < G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(e_actor_get(e, ib)->brain.mode, E_AI_WALK_FLEE);
}

/* An AI driver killed in its car: the car is not AI-driven any more. */
E_TEST(killed_ai_driver_leaves_an_empty_car)
{
    e_engine *e = start(0);
    int vi, ci, f;
    e_vehicle *v = spawn_car(e, 32, 8, YAW_SOUTH, &vi);
    e_actor *d;
    E_REQUIRE(e != NULL);
    ci = e_actor_spawn(e, G_ACTOR_PLAYER, v->body.x, v->body.z, v->heading, E_CTRL_AI, 0);
    E_REQUIRE(e_vehicle_try_enter(e, ci) == vi);
    d = e_actor_get(e, ci);
    e_ai_set_enabled(e, 1);
    run(e, 0, FPS);
    E_CHECK(e_ai_driver_of(e, v) == d);
    e_actor_kill(e, ci, g_player_index());
    E_CHECK(e_ai_driver_of(e, v) == NULL);
    E_CHECK_EQ_INT(v->driver, -1);
    E_CHECK_EQ_INT(d->last_attacker, g_player_index());
    for (f = 0; f < 5 * FPS; f++) {
        frame(e, 0);
        E_CHECK_EQ_INT(pool_errors(e), 0);
    }
    E_CHECK_EQ_INT(v->speed, 0);
    E_CHECK(!(d->flags & E_ACTOR_ACTIVE) || (d->flags & E_ACTOR_DEAD));
    e_ai_set_enabled(e, 0);
}

/* ------------------------------------------------------------------------- */
/* Corpses and the spawner                                                   */
/* ------------------------------------------------------------------------- */

E_TEST(corpses_despawn)
{
    e_engine *e = start(1);
    const e_actor *p = g_player();
    int ia, ib, is, ip, f, gone_a = -1, gone_b = -1;
    E_REQUIRE(e != NULL);
    /* The player stands at (31, 24) facing south, the camera north of it.
     * A corpse in view 4 m ahead: removed after G_AI_CORPSE_TIME. A corpse
     * 29 m to the east (hidden, out of the 18 m ring): sooner. Script and
     * persistent corpses are left to their owner. */
    ia = spawn(e, 31, 28, 0, E_CTRL_AI);
    ib = spawn(e, 60, 22, 0, E_CTRL_AI);
    is = spawn(e, 20, 22, 0, E_CTRL_SCRIPT);
    ip = e_actor_spawn(e, G_ACTOR_PLAYER, FX(22), FX(22), 0, E_CTRL_AI, E_ACTOR_PERSISTENT);
    E_REQUIRE(ip >= 0);
    e_actor_kill(e, ia, -1);
    e_actor_kill(e, ib, -1);
    e_actor_kill(e, is, -1);
    e_actor_kill(e, ip, -1);
    for (f = 0; f < 25 * FPS; f++) {
        frame(e, 0);
        if (gone_a < 0 && !(e_actor_get(e, ia)->flags & E_ACTOR_DEAD)) gone_a = f;
        if (gone_b < 0 && !(e_actor_get(e, ib)->flags & E_ACTOR_DEAD)) gone_b = f;
    }
    printf("  corpse in view removed after %.2f s, hidden one after %.2f s\n",
           gone_a / (double)FPS, gone_b / (double)FPS);
    E_CHECK(gone_a >= 20 * FPS - 2 && gone_a <= 20 * FPS + 8);
    E_CHECK(gone_b >= 0 && gone_b < 6 * FPS);
    E_CHECK(e_actor_get(e, is)->flags & E_ACTOR_DEAD);
    E_CHECK(e_actor_get(e, ip)->flags & E_ACTOR_DEAD);

    /* The dead player is never removed (debug mode: not respawned). */
    run(e, E_BTN_START, 1);
    e_actor_kill(e, g_player_index(), -1);
    run(e, 0, 30 * FPS);
    E_CHECK(p->flags & E_ACTOR_ACTIVE);
    E_CHECK(p->flags & E_ACTOR_DEAD);
    E_CHECK_EQ_INT(p->ctrl, E_CTRL_PLAYER);
}

/* A minute of killing every AI pedestrian the spawner brings: the pool
 * never overflows, the invariants hold, corpses come and go. */
E_TEST(killing_spree_keeps_the_pools_sane)
{
    e_engine *e = start(1);
    int f, i, kills = 0, worst = 0, max_corpses = 0, bad = 0;
    E_REQUIRE(e != NULL);
    for (f = 0; f < 60 * FPS; f++) {
        int corpses = 0;
        frame(e, (f / (3 * FPS)) % 2 ? E_BTN_UP : E_BTN_LEFT);
        if (f % (FPS / 2) == 0) {
            for (i = 0; i < G_MAX_CHARACTERS; i++) {
                e_actor *ch = e_actor_get(e, i);
                if (e_ai_is_walker(ch)) {
                    e_actor_damage(e, i, 1000, g_player_index());
                    kills++;
                    break;
                }
            }
        }
        for (i = 0; i < G_MAX_CHARACTERS; i++) {
            const e_actor *ch = e_actor_get(e, i);
            if ((ch->flags & E_ACTOR_DEAD) && (ch->flags & E_ACTOR_ACTIVE)) {
                corpses++;
                if (ch->dead_time > worst) worst = ch->dead_time;
            }
        }
        if (corpses > max_corpses) max_corpses = corpses;
        bad += pool_errors(e);
        E_REQUIRE(e_actor_count(e) <= G_MAX_CHARACTERS);
        E_REQUIRE(e_vehicle_count(e) <= G_MAX_VEHICLES);
    }
    printf("  %d kills, at most %d corpses at once, oldest %.2f s\n", kills, max_corpses,
           worst / 64.0);
    E_CHECK(kills >= 20);
    E_CHECK_EQ_INT(bad, 0);
    E_CHECK(worst <= (int)E_ACTOR_DEAD_TICKS(G_AI_CORPSE_TIME) + 16);
    E_CHECK(e_actor_alive(g_player()));
    /* A free slot always stays for the player and story characters. */
    E_CHECK(e_actor_count(e) <= G_MAX_CHARACTERS - G_AI_FREE_CHARS);
}

/* ------------------------------------------------------------------------- */
/* Player death and respawn                                                  */
/* ------------------------------------------------------------------------- */

E_TEST(player_dies_and_respawns)
{
    e_engine *e = start(0);
    e_actor *p = g_player();
    int pi = g_player_index(), other, f;
    e_fx x0, z0;
    const int respawn = (int)((G_PLAYER_RESPAWN_TIME * (int64_t)FPS) >> E_FX_SHIFT);
    E_REQUIRE(e != NULL);
    run(e, E_BTN_UP, FPS);                      /* walk away from the spawn */
    run(e, E_BTN_SELECT, 1);                    /* pistol in hand */
    run(e, 0, 1);
    E_CHECK_EQ_INT(arms_of(p)->weapon, G_WPN_PISTOL);
    arms_of(p)->ammo[0] = 17;
    e_actor_damage(e, pi, 40, -1);
    E_CHECK_EQ_INT(e_actor_damage(e, pi, 200, -1), 1);
    x0 = p->body.x;
    z0 = p->body.z;

    /* Input ignored while dead; the camera keeps looking at the body. */
    for (f = 0; f < respawn - 2; f++) {
        frame(e, E_BTN_UP | E_BTN_LEFT);
        E_REQUIRE(p->flags & E_ACTOR_DEAD);
    }
    E_CHECK_EQ_INT(p->body.x, x0);
    E_CHECK_EQ_INT(p->body.z, z0);
    {
        e_camera *cam = e_engine_camera(e);
        double dx = TO_D(cam->pos.x - x0), dz = TO_D(cam->pos.z - z0);
        double d = sqrt(dx * dx + dz * dz);
        printf("  camera %.2f m from the body, %.2f m above it\n", d,
               TO_D(cam->pos.y - p->body.y));
        E_CHECK(d < TO_D(G_CAM_DIST) + 0.5);
        E_CHECK(cam->pos.y > p->body.y + FX(1));          /* above the body */
        E_CHECK_EQ_INT(g_get_state()->cam.focus.y, p->body.y + G_CAM_DEAD_FOCUS);
    }
    E_CHECK(g_set_player(pi) == 0);             /* a corpse cannot be played */
    other = spawn(e, 20, 22, 0, E_CTRL_SCRIPT);
    e_actor_kill(e, other, -1);
    E_CHECK(g_set_player(other) == 0);
    E_CHECK_EQ_INT(g_player_index(), pi);

    run(e, 0, 4);
    E_CHECK(e_actor_alive(p));
    E_CHECK_EQ_INT(p->health, G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(p->body.x, g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(p->body.z, g_game_data.spawn_pos[2]);
    E_CHECK_EQ_INT(arms_of(p)->ammo[0], 17);
    E_CHECK_EQ_INT(arms_of(p)->ammo[1], G_WPN_START_RIFLE_AMMO);
    E_CHECK_EQ_INT(arms_of(p)->weapon, G_WPN_PISTOL);
    E_CHECK_EQ_INT(p->ctrl, E_CTRL_PLAYER);
    /* And plays again. */
    run(e, E_BTN_UP, FPS / 2);
    E_CHECK(p->body.x != g_game_data.spawn_pos[0] || p->body.z != g_game_data.spawn_pos[2]);
}

E_TEST(player_killed_while_driving_respawns_on_foot)
{
    e_engine *e = start(0);
    e_actor *p = g_player();
    int pi = g_player_index(), vi;
    e_vehicle *v;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, TO_D(p->body.x) + 2.2, TO_D(p->body.z), YAW_SOUTH, &vi);
    run(e, G_BTN_USE, 1);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    run(e, E_BTN_UP, FPS);
    e_actor_kill(e, pi, -1);
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(v->driver, -1);
    run(e, E_BTN_UP, 2 * FPS);
    E_CHECK(v->speed < FX(3));                  /* coasting down, nobody drives */
    run(e, 0, 2 * FPS);
    E_CHECK(e_actor_alive(p));
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(p->body.x, g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(pool_errors(e), 0);
}

E_TEST(debug_select_revives)
{
    e_engine *e = start(0);
    e_actor *p = g_player();
    E_REQUIRE(e != NULL);
    e_actor_kill(e, g_player_index(), -1);
    run(e, E_BTN_START, 1);
    run(e, 0, 10 * FPS);                        /* debug: no automatic respawn */
    E_CHECK(p->flags & E_ACTOR_DEAD);
    run(e, E_BTN_SELECT, 1);
    E_CHECK(e_actor_alive(p));
    E_CHECK_EQ_INT(p->health, G_CHAR_MAX_HEALTH);
    run(e, E_BTN_START, 1);
    E_CHECK(e_actor_alive(p));
}

/* ------------------------------------------------------------------------- */
/* Water                                                                     */
/* ------------------------------------------------------------------------- */

/* The small map with water across it: the cells of z 40..42 m (chunk row 1,
 * cell row 4), over the road and the pavements alike. */
#define WET_Z0 40.0
static e_game_data g_wet;
static e_chunk g_wet_chunks[4];
static e_cell g_wet_cells[2][E_CHUNK_CELL_COUNT];

static const e_game_data *wet_data(void)
{
    int k, x;
    g_wet = g_game_data;
    E_REQUIRE(g_wet.chunks_w == 2 && g_wet.chunks_h == 2);
    memcpy(g_wet_chunks, g_game_data.chunks, sizeof(g_wet_chunks));
    for (k = 0; k < 2; k++) {
        e_chunk *ch = &g_wet_chunks[2 + k];
        E_REQUIRE(ch->cells != NULL);
        memcpy(g_wet_cells[k], ch->cells, sizeof(g_wet_cells[k]));
        for (x = 0; x < E_CHUNK_CELLS; x++) {
            g_wet_cells[k][4 * E_CHUNK_CELLS + x].flags |= E_CELL_WATER;
        }
        ch->cells = g_wet_cells[k];
    }
    g_wet.chunks = g_wet_chunks;
    return &g_wet;
}

static e_engine *start_wet(void)
{
    e_engine *e;
    g_prev_held = 0;
    e = e_init(wet_data());
    e_ai_seed(e, 1234);
    e_ai_set_enabled(e, 0);
    if (e != NULL) e_render(e, present_none, NULL);
    return e;
}

E_TEST(water_is_wet_only_at_its_top)
{
    e_engine *e = start_wet();
    const e_world *w;
    e_fx top;
    E_REQUIRE(e != NULL);
    w = e_engine_world(e);
    top = e_cell_top(e_world_cell_at_pos(w, FX(31), FX(41)));
    E_CHECK(e_world_in_water(w, FX(31), top, FX(41)));
    E_CHECK(e_world_in_water(w, FX(31), top + E_WATER_REACH, FX(41)));
    /* A bridge deck one height step above it is dry. */
    E_CHECK(!e_world_in_water(w, FX(31), top + E_HEIGHT_STEP, FX(41)));
    E_CHECK(!e_world_in_water(w, FX(31), top, FX(39.5)));
    E_CHECK(!e_world_in_water(w, FX(31), top, FX(42.5)));
}

E_TEST(walking_into_water_drowns)
{
    e_engine *e = start_wet();
    e_actor *a;
    int ai, f;
    E_REQUIRE(e != NULL);
    ai = spawn(e, 31, 36, YAW_SOUTH, E_CTRL_SCRIPT);
    a = e_actor_get(e, ai);
    for (f = 0; f < 4 * FPS && e_actor_alive(a); f++) {
        a->intent = intent(E_FX_ONE, 0, 0);
        frame(e, 0);
        if (e_actor_alive(a)) E_CHECK(a->body.z < FX(WET_Z0));
    }
    E_CHECK(a->flags & E_ACTOR_DEAD);
    E_CHECK_EQ_INT(a->last_attacker, -1);
    E_CHECK(a->body.z >= FX(WET_Z0) && a->body.z < FX(WET_Z0 + 2));
    printf("  drowned after %.2f s\n", (double)f / FPS);
    E_CHECK_EQ_INT(pool_errors(e), 0);
}

E_TEST(a_car_in_water_sinks_and_its_driver_drowns)
{
    e_engine *e = start_wet();
    e_vehicle *v;
    int vi, di, other, f;
    e_fx x, z;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 32, 30, YAW_SOUTH, &vi);
    di = driver_for(e, vi);
    for (f = 0; f < 4 * FPS && !(v->flags & E_VEHICLE_SUNK); f++) {
        e_actor_get(e, di)->intent = intent(E_FX_ONE, 0, 0);
        frame(e, 0);
    }
    E_REQUIRE(v->flags & E_VEHICLE_SUNK);
    printf("  sank after %.2f s\n", (double)f / FPS);
    E_CHECK_EQ_INT(v->speed, 0);
    E_CHECK_EQ_INT(v->driver, -1);
    E_CHECK(e_actor_get(e, di)->flags & E_ACTOR_DEAD);
    E_CHECK(!(e_actor_get(e, di)->flags & E_ACTOR_IN_VEHICLE));
    /* It stays where it sank, and no one gets in. */
    x = v->body.x;
    z = v->body.z;
    run(e, 0, FPS);
    E_CHECK_EQ_INT(v->body.x, x);
    E_CHECK_EQ_INT(v->body.z, z);
    other = spawn(e, TO_D(x) + 2.2, TO_D(z) - 3, YAW_SOUTH, E_CTRL_SCRIPT);
    E_CHECK_EQ_INT(e_vehicle_try_enter(e, other), -1);
    E_CHECK_EQ_INT(pool_errors(e), 0);
}
