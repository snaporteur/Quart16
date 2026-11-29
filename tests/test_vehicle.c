/*
 * test_vehicle.c - the engine's vehicles (e_vehicle.h) as the demo's car, on
 * the small test map: the bicycle model (top
 * speed, braking, reverse, steering radius, no turning in place), the grid
 * collisions (head-on hit at the top speed and the max dt, sliding, kerbs,
 * the ramp), characters and other cars, entering, leaving, pulling an AI
 * driver out, a blocked exit side, and g_set_player while driving.
 *
 * Runs on the small test map (generated small/data.c) with the whole game built
 * in (game_unity.h). The physics tests call e_vehicle_step directly (no
 * e_update, so nothing else moves the car); the enter / leave tests run full
 * frames with the player's buttons. The small map (2 m cells):
 *   - roads (height 0): x 28..36 (north-south) and z 28..36 (east-west);
 *   - everything else is sidewalk or grass at 0.25 m (a kerb of 0.25 m);
 *   - buildings (9.25 m) at x 8..16 z 8..16, x 44..50 z 12..18, ...;
 *   - a ramp along +X at z 48..52, x 42..50 (0.25 -> 2.25 m), then a 2.25 m
 *     plateau to x 54 and a drop back to the sidewalk.
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"
#include "game_unity.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

#define DT E_FX_FRAC(1, 30)
#define FPS 30

#define YAW_NORTH 0
#define YAW_WEST  E_ANGLE_QUARTER
#define YAW_SOUTH E_ANGLE_HALF
#define YAW_EAST  E_ANGLE_3QUARTER

static const double PI = 3.14159265358979323846;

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

/* The AI is off: no spawned traffic, no brain, only this file moves
 * cars and characters (tests/test_ai.c tests the AI with real cars). */
static e_engine *start(void)
{
    e_engine *e;
    g_prev_held = 0;
    e = e_init(&g_game_data);
    e_ai_set_enabled(e, 0);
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

static e_vehicle *spawn_car(e_engine *e, double x, double z, e_angle heading)
{
    int i = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(x), FX(z), heading, 0);
    E_REQUIRE(i >= 0);
    return e_vehicle_get(e, i);
}

/* Mask of the probes of a car that are in a wall (0: the car is clear). */
static unsigned in_wall(e_engine *e, const e_vehicle *v)
{
    return e_vehicle_blocked(e, v);
}

static double heading_rad(e_angle a)
{
    return (double)a * 2.0 * PI / 65536.0;
}

/* Signed heading change b - a, in radians. */
static double turned(e_angle a, e_angle b)
{
    return (double)(int16_t)(e_angle)(b - a) * 2.0 * PI / 65536.0;
}

/* Distance from a character's centre to the outline of car v (0 inside). */
static double outline_dist(const e_vehicle *v, const e_actor *ch)
{
    double h = heading_rad(v->heading);
    double dx = TO_D(ch->body.x - v->body.x), dz = TO_D(ch->body.z - v->body.z);
    double lr = cos(h) * dx - sin(h) * dz, lf = -sin(h) * dx - cos(h) * dz;
    double ox = fabs(lr) - TO_D(G_VEH_HALF_W), oz = fabs(lf) - TO_D(G_VEH_HALF_L);
    if (ox < 0) ox = 0;
    if (oz < 0) oz = 0;
    return sqrt(ox * ox + oz * oz);
}

/* ------------------------------------------------------------------------- */
/* Pool                                                                      */
/* ------------------------------------------------------------------------- */

E_TEST(spawn_and_remove)
{
    e_engine *e = start();
    e_vehicle *v;
    int i, n = 0;
    E_REQUIRE(e != NULL);
    E_CHECK_EQ_INT(e_vehicle_count(e), 0);
    v = spawn_car(e, 32, 10, YAW_SOUTH);
    E_CHECK_EQ_INT(v->flags, E_VEHICLE_ACTIVE);
    E_CHECK_EQ_INT(v->prefab, DATA_PREFAB_CAR);
    E_CHECK_EQ_INT(v->driver, -1);
    E_CHECK_EQ_INT(v->brain.lane, E_LANE_NONE);
    E_CHECK_EQ_INT(v->brain.next_lane, E_LANE_NONE);
    E_CHECK_EQ_INT(v->body.y, 0);            /* on the road */
    E_CHECK_EQ_INT(v->speed, 0);
    E_CHECK_EQ_INT(e_vehicle_count(e), 1);
    /* Fill the pool. */
    for (i = 1; i < G_MAX_VEHICLES; i++) {
        n += e_vehicle_spawn(e, G_VEHICLE_CAR, FX(32), FX(10 + 5 * i), YAW_SOUTH, 0) >= 0;
    }
    E_CHECK_EQ_INT(n, G_MAX_VEHICLES - 1);
    E_CHECK_EQ_INT(e_vehicle_spawn(e, G_VEHICLE_CAR, FX(32), FX(60), 0, 0), -1);
    E_CHECK_EQ_INT(e_vehicle_remove(e, 3), 1);
    E_CHECK_EQ_INT(e_vehicle_remove(e, 3), 0);
    E_CHECK_EQ_INT(e_vehicle_remove(e, -1), 0);
    E_CHECK_EQ_INT(e_vehicle_count(e), G_MAX_VEHICLES - 1);
    E_CHECK(e_vehicle_get(e, G_MAX_VEHICLES) == NULL);
    /* A car on the sidewalk stands on it. */
    E_CHECK_EQ_INT(e_vehicle_get(e, e_vehicle_spawn(e, G_VEHICLE_CAR, FX(22), FX(22), 0, 0))->body.y,
                   E_FX_FRAC(1, 4));
}

/* ------------------------------------------------------------------------- */
/* Speed                                                                     */
/* ------------------------------------------------------------------------- */

E_TEST(accelerates_to_the_top_speed)
{
    e_engine *e = start();
    e_vehicle *v;
    e_intent gas = intent(E_FX_ONE, 0, 0);
    int i, t_top = -1;
    e_fx peak = 0;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 32, 4, YAW_SOUTH);
    for (i = 0; i < 4 * FPS; i++) {
        e_vehicle_step(e, v, &gas, DT);
        peak = e_fxmax(peak, v->speed);
        if (t_top < 0 && v->speed == G_VEH_MAX_SPEED) t_top = i + 1;
    }
    printf("  0 -> 14 m/s in %.2f s, %.1f m\n", t_top / (double)FPS, TO_D(v->body.z) - 4);
    E_CHECK(t_top > 0);
    E_CHECK(t_top >= 2 * FPS && t_top <= 3 * FPS);   /* ~2.5 s */
    E_CHECK_EQ_INT(peak, G_VEH_MAX_SPEED);
    E_CHECK_EQ_INT(v->speed, G_VEH_MAX_SPEED);
    /* Straight down the road. */
    E_CHECK_EQ_INT(v->heading, YAW_SOUTH);
    E_CHECK(abs(v->body.x - FX(32)) < E_FX_FRAC(1, 100));
    E_CHECK(v->body.z > FX(30));
    E_CHECK_EQ_INT(in_wall(e, v), 0);

    /* Half throttle holds about half the top speed. */
    {
        e_intent half = intent(E_FX_FRAC(1, 2), 0, 0);
        e_vehicle *u = spawn_car(e, 34, 2, YAW_SOUTH);
        for (i = 0; i < 2 * FPS; i++) e_vehicle_step(e, u, &half, DT);
        E_CHECK_NEAR(TO_D(u->speed), 7.0, 0.01);
    }
}

E_TEST(brakes_then_reverses)
{
    e_engine *e = start();
    e_vehicle *v;
    e_intent brake = intent(-E_FX_ONE, 0, 0), none = intent(0, 0, 0);
    int i, t_stop = -1;
    e_fx z0, coast_z0;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 32, 4, YAW_SOUTH);
    v->speed = G_VEH_MAX_SPEED;
    z0 = v->body.z;
    for (i = 0; i < 3 * FPS; i++) {
        e_vehicle_step(e, v, &brake, DT);
        if (t_stop < 0 && v->speed == 0) {
            t_stop = i + 1;
            printf("  14 -> 0 m/s in %.2f s over %.1f m\n", t_stop / (double)FPS,
                   TO_D(v->body.z - z0));
            E_CHECK(t_stop <= 6 * FPS / 5);                 /* <= 1.2 s */
            E_CHECK(v->body.z - z0 < FX(10));
        }
        if (t_stop < 0) {
            E_CHECK(v->speed > 0);                          /* no reverse while braking */
        }
    }
    E_CHECK(t_stop > 0);
    /* Holding the brake, it then reverses up to 4 m/s, and no further. */
    E_CHECK_EQ_INT(v->speed, -G_VEH_MAX_REVERSE);
    E_CHECK(v->body.z < z0 + FX(10));                       /* backed up */
    E_CHECK_EQ_INT(v->heading, YAW_SOUTH);

    /* Throttle while reversing brakes first, then goes forward. */
    {
        e_intent gas = intent(E_FX_ONE, 0, 0);
        e_vehicle_step(e, v, &gas, DT);
        E_CHECK(v->speed < 0 && v->speed > -G_VEH_MAX_REVERSE);
        for (i = 0; i < FPS / 2; i++) e_vehicle_step(e, v, &gas, DT);
        E_CHECK(v->speed > 0);
    }

    /* Coasting from the top speed stops it in a few seconds. */
    v->speed = G_VEH_MAX_SPEED;
    coast_z0 = v->body.z;
    for (i = 0; i < 8 * FPS && v->speed > 0; i++) e_vehicle_step(e, v, &none, DT);
    printf("  coast 14 -> 0 m/s in %.2f s over %.1f m\n", i / (double)FPS,
           TO_D(v->body.z - coast_z0));
    E_CHECK(i > 3 * FPS && i < 5 * FPS);
    E_CHECK_EQ_INT(v->speed, 0);
}

/* ------------------------------------------------------------------------- */
/* Steering                                                                  */
/* ------------------------------------------------------------------------- */

/* Radius of the arc driven at `speed` with full lock for `frames`: arc
 * length / heading change. */
static double radius_at(e_engine *e, double speed, double x, double z, e_angle heading, int frames,
                        e_fx turn)
{
    e_vehicle *v = spawn_car(e, x, z, heading);
    e_intent it = intent(e_fxdiv(FX(speed), G_VEH_MAX_SPEED), turn, 0);
    double arc = 0;
    e_angle h0;
    int i;
    v->speed = FX(speed);
    v->steer = turn;
    h0 = v->heading;
    for (i = 0; i < frames; i++) {
        e_fx px = v->body.x, pz = v->body.z;
        e_vehicle_step(e, v, &it, DT);
        arc += hypot(TO_D(v->body.x - px), TO_D(v->body.z - pz));
    }
    E_CHECK_EQ_INT(in_wall(e, v), 0);
    E_CHECK(!(v->flags & E_VEHICLE_CONTACT));
    E_CHECK_NEAR(TO_D(v->speed), speed, 0.05);
    {
        double r = arc / fabs(turned(h0, v->heading));
        /* Left (turn > 0) is counter-clockwise: the heading grows. */
        E_CHECK(turn > 0 ? (int16_t)(e_angle)(v->heading - h0) > 0
                         : (int16_t)(e_angle)(v->heading - h0) < 0);
        e_vehicle_remove(e, (int)(v - e_vehicle_get(e, 0)));
        return r;
    }
}

E_TEST(steering_radius)
{
    e_engine *e = start();
    double r_slow, r_mid, r_fast, r_right;
    E_REQUIRE(e != NULL);
    /* On the crossing and down the north-south road. */
    r_slow = radius_at(e, 4.0, 32, 30, YAW_SOUTH, FPS, E_FX_ONE);
    r_mid = radius_at(e, 7.0, 32, 4, YAW_SOUTH, FPS / 3, E_FX_ONE);
    r_fast = radius_at(e, 14.0, 32, 4, YAW_SOUTH, FPS / 6, E_FX_ONE);
    r_right = radius_at(e, 4.0, 32, 30, YAW_SOUTH, FPS, -E_FX_ONE);
    printf("  full-lock radius: %.2f m at 4 m/s, %.2f m at 7 m/s, %.2f m at 14 m/s\n", r_slow,
           r_mid, r_fast);
    E_CHECK_NEAR(r_slow, 5.0, 0.1);
    E_CHECK_NEAR(r_mid, 5.0, 0.1);
    E_CHECK_NEAR(r_right, r_slow, 0.01);
    /* Above ~7.9 m/s the yaw rate is capped at 90 deg/s: r = v / (pi / 2). */
    E_CHECK_NEAR(r_fast, 14.0 / (PI / 2), 0.15);

    /* Half lock: twice the radius. */
    E_CHECK_NEAR(radius_at(e, 4.0, 32, 30, YAW_SOUTH, FPS, E_FX_FRAC(1, 2)), 10.0, 0.2);
}

E_TEST(no_turning_at_zero_speed)
{
    e_engine *e = start();
    e_vehicle *v;
    e_intent left = intent(0, E_FX_ONE, 0);
    int i;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 32, 20, YAW_SOUTH);
    for (i = 0; i < 2 * FPS; i++) e_vehicle_step(e, v, &left, DT);
    E_CHECK_EQ_INT(v->heading, YAW_SOUTH);
    E_CHECK_EQ_INT(v->body.x, FX(32));
    E_CHECK_EQ_INT(v->body.z, FX(20));
    E_CHECK_EQ_INT(v->steer, E_FX_ONE);      /* the wheels did turn */
    /* Reversing with the wheels to the left turns the car clockwise. */
    {
        e_intent back_left = intent(-E_FX_ONE, E_FX_ONE, 0);
        for (i = 0; i < FPS; i++) e_vehicle_step(e, v, &back_left, DT);
        E_CHECK((int16_t)(e_angle)(v->heading - YAW_SOUTH) < 0);
    }
}

/* ------------------------------------------------------------------------- */
/* Grid collisions                                                           */
/* ------------------------------------------------------------------------- */

/* Head-on into a building at the top speed with the max dt (0.1 s: 1.4 m a
 * step), and with a dt above the max (clamped): flush stop, never inside. */
E_TEST(head_on_wall_hit_does_not_tunnel)
{
    static const e_fx dts[] = { E_FX_FRAC(1, 10), E_FX_FRAC(1, 4), E_FX_FRAC(1, 30) };
    e_engine *e = start();
    e_intent gas = intent(E_FX_ONE, 0, 0);
    unsigned k;
    E_REQUIRE(e != NULL);
    for (k = 0; k < E_ARRAY_COUNT(dts); k++) {
        /* North into the south face (z = 16) of the building x 8..16 z 8..16;
         * and west into its east face (x = 16). */
        e_vehicle *v = spawn_car(e, 12, 30, YAW_NORTH);
        e_vehicle *u = spawn_car(e, 30, 12, YAW_WEST);
        int i, inside = 0;
        v->speed = u->speed = G_VEH_MAX_SPEED;
        for (i = 0; i < 40; i++) {
            e_vehicle_step(e, v, &gas, dts[k]);
            e_vehicle_step(e, u, &gas, dts[k]);
            inside |= in_wall(e, v) | in_wall(e, u);
        }
        E_CHECK_EQ_INT(inside, 0);
        /* Flush: the front (2.1 m ahead) within 5 cm of the face. */
        E_CHECK(v->body.z >= FX(16) + G_VEH_HALF_L);
        E_CHECK(v->body.z < FX(16) + G_VEH_HALF_L + FX(0.05));
        E_CHECK(u->body.x >= FX(16) + G_VEH_HALF_L);
        E_CHECK(u->body.x < FX(16) + G_VEH_HALF_L + FX(0.05));
        /* Stopped against it, even with the throttle held. */
        E_CHECK_EQ_INT(v->speed, 0);
        E_CHECK_EQ_INT(u->speed, 0);
        E_CHECK_EQ_INT(v->body.x, FX(12));
        E_CHECK_EQ_INT(v->heading, YAW_NORTH);
        e_vehicle_remove(e, 0);
        e_vehicle_remove(e, 1);
    }
}

/* The map border at full speed and every heading: never out of the map. */
E_TEST(border_holds_at_any_angle)
{
    e_engine *e = start();
    e_intent gas = intent(E_FX_ONE, 0, 0);
    int a, bad = 0;
    E_REQUIRE(e != NULL);
    for (a = 0; a < 16; a++) {
        e_vehicle *v = spawn_car(e, 32, 32, (e_angle)(a * 0x1000 + 0x0400));
        int i;
        v->speed = G_VEH_MAX_SPEED;
        for (i = 0; i < 60; i++) {
            e_vehicle_step(e, v, &gas, E_FX_FRAC(1, 10));
            bad += in_wall(e, v) != 0;
        }
        bad += v->body.x < G_VEH_HALF_W || v->body.x > FX(64) - G_VEH_HALF_W ||
               v->body.z < G_VEH_HALF_W || v->body.z > FX(64) - G_VEH_HALF_W;
        e_vehicle_remove(e, 0);
    }
    E_CHECK_EQ_INT(bad, 0);
}

/* 20 degrees into the west border: it slides along it, keeps most of its
 * speed, and stays flush. */
E_TEST(slides_along_a_wall)
{
    e_engine *e = start();
    e_vehicle *v;
    e_intent gas = intent(E_FX_ONE, 0, 0);
    int i, contact = 0;
    e_fx z0;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 3, 40, E_ANGLE_DEG(20));
    v->speed = E_FX(12);
    z0 = v->body.z;
    for (i = 0; i < 2 * FPS; i++) {
        e_vehicle_step(e, v, &gas, DT);
        contact += (v->flags & E_VEHICLE_CONTACT) != 0;
        E_CHECK_EQ_INT(in_wall(e, v), 0);
    }
    printf("  slide: %d contact frames, %.1f m north, speed %.2f m/s\n", contact,
           TO_D(z0 - v->body.z), TO_D(v->speed));
    E_CHECK(contact > FPS);
    E_CHECK(z0 - v->body.z > FX(15));          /* went on north along the wall */
    E_CHECK(v->body.x < FX(2.6));              /* against it */
    E_CHECK(v->body.x > FX(0.9));
    /* Capped at 14 cos^2(20 deg) = 12.4 m/s, not stopped. */
    E_CHECK_NEAR(TO_D(v->speed), 14.0 * cos(20 * PI / 180) * cos(20 * PI / 180), 0.05);
    E_CHECK_EQ_INT(v->heading, E_ANGLE_DEG(20));
    /* Steering away frees it. */
    {
        e_intent away = intent(E_FX_ONE, -E_FX_ONE, 0);
        for (i = 0; i < FPS / 2; i++) e_vehicle_step(e, v, &away, DT);
        E_CHECK(!(v->flags & E_VEHICLE_CONTACT));
    }
}

/* Off the road onto the sidewalk: the 0.25 m kerb is climbed, and down
 * again. */
E_TEST(climbs_a_kerb)
{
    e_engine *e = start();
    e_vehicle *v;
    e_intent gas = intent(E_FX_FRAC(1, 2), 0, 0);
    int i;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 32, 42, YAW_WEST);        /* on the road, kerb at x = 28 */
    for (i = 0; i < 2 * FPS; i++) e_vehicle_step(e, v, &gas, DT);
    E_CHECK(v->body.x < FX(22));
    E_CHECK_EQ_INT(v->body.y, E_FX_FRAC(1, 4));
    E_CHECK(v->body.on_ground);
    E_CHECK(!(v->flags & E_VEHICLE_CONTACT));
    v->heading = YAW_EAST;
    for (i = 0; i < 4 * FPS && v->body.x < FX(32); i++) e_vehicle_step(e, v, &gas, DT);
    E_CHECK(v->body.x >= FX(32));
    E_CHECK_EQ_INT(v->body.y, 0);
    E_CHECK(v->body.on_ground);
}

/* Up the ramp (x 42..50 at z 48..52) onto the 2.25 m plateau, then off its
 * end at x = 54: a fall back to the sidewalk. */
E_TEST(climbs_the_ramp_and_drops_off)
{
    e_engine *e = start();
    e_vehicle *v;
    e_intent gas = intent(E_FX_FRAC(1, 2), 0, 0);
    int i, airborne = 0, top = 0;
    e_fx prev_y = 0;
    E_REQUIRE(e != NULL);
    v = spawn_car(e, 33, 50, YAW_EAST);
    for (i = 0; i < 9 * FPS / 2; i++) {
        e_vehicle_step(e, v, &gas, DT);
        E_CHECK_EQ_INT(in_wall(e, v), 0);
        if (v->body.x < FX(52)) {
            E_CHECK(v->body.y >= prev_y);       /* climbing, never sinking */
            prev_y = v->body.y;
        }
        if (v->body.x > FX(51) && v->body.x < FX(52)) top |= v->body.y == FX(2.25);
        airborne += !v->body.on_ground;
    }
    E_CHECK(top);
    E_CHECK(airborne > 0);                      /* fell off the plateau */
    E_CHECK(v->body.x > FX(58));
    E_CHECK_EQ_INT(v->body.y, E_FX_FRAC(1, 4));
    E_CHECK(v->body.on_ground);
    E_CHECK(v->speed > E_FX(3));
}

/* ------------------------------------------------------------------------- */
/* Characters and other cars                                                 */
/* ------------------------------------------------------------------------- */

E_TEST(pushes_characters_aside)
{
    e_engine *e = start();
    e_vehicle *v;
    e_actor *ped;
    /* 2 m/s, under G_VEH_CRUSH_SPEED: a faster car runs the pedestrian over
     * (tests/test_death.c). */
    e_intent gas = intent(e_fxdiv(E_FX(2), G_VEH_MAX_SPEED), 0, 0);
    int i, ip, worst = 0;
    E_REQUIRE(e != NULL);
    /* A pedestrian standing in the middle of the road, in the car's way. */
    ip = e_actor_spawn(e, G_ACTOR_PLAYER, FX(32.2), FX(20), 0, E_CTRL_SCRIPT, 0);
    ped = e_actor_get(e, ip);
    v = spawn_car(e, 32, 14, YAW_SOUTH);
    v->speed = E_FX(2);
    for (i = 0; i < 6 * FPS; i++) {
        e_vehicle_step(e, v, &gas, DT);
        if (outline_dist(v, ped) < TO_D(G_CHAR_HALF_W) - 0.01) worst++;
    }
    E_CHECK_EQ_INT(worst, 0);
    E_CHECK(v->body.z > FX(24));                /* drove past */
    E_CHECK(ped->body.x > FX(33));              /* shoved to the east, its side */
    E_CHECK(ped->body.z < FX(22));              /* not carried along */
    E_CHECK_EQ_INT(ped->health, G_CHAR_MAX_HEALTH);  /* too slow to hurt */

    /* A character walking into a parked car is kept out of it (the frame
     * steps the parked car after the characters). */
    {
        e_vehicle *p = spawn_car(e, 20, 40, YAW_SOUTH);
        e_actor *wk = e_actor_get(e, e_actor_spawn(e, G_ACTOR_PLAYER, FX(17), FX(40), YAW_EAST,
                                                            E_CTRL_SCRIPT, 0));
        wk->intent = intent(E_FX_ONE, 0, 0);
        run(e, 0, 2 * FPS);
        E_CHECK(outline_dist(p, wk) >= TO_D(G_CHAR_HALF_W) - 0.01);
        E_CHECK(wk->body.x < p->body.x);
    }
}

E_TEST(cars_do_not_pass_through_each_other)
{
    e_engine *e = start();
    e_vehicle *a, *b;
    e_intent gas = intent(E_FX_ONE, 0, 0), none = intent(0, 0, 0);
    int i, overlap = 0;
    E_REQUIRE(e != NULL);
    b = spawn_car(e, 32, 24, YAW_SOUTH);        /* parked */
    a = spawn_car(e, 32, 4, YAW_SOUTH);
    a->speed = G_VEH_MAX_SPEED;
    for (i = 0; i < 2 * FPS; i++) {
        e_vehicle_step(e, b, &none, DT);
        e_vehicle_step(e, a, &gas, DT);
        overlap += b->body.z - a->body.z < 2 * G_VEH_HALF_L - FX(0.05);
    }
    E_CHECK_EQ_INT(overlap, 0);
    E_CHECK(b->body.z - a->body.z < 2 * G_VEH_HALF_L + FX(0.3));  /* pressed against it */
    E_CHECK_EQ_INT(b->body.z, FX(24));          /* not moved */
    /* It bounced back on the first contact. */
    a->speed = G_VEH_MAX_SPEED;
    e_vehicle_step(e, a, &none, DT);
    E_CHECK(a->speed < 0);
}

/* ------------------------------------------------------------------------- */
/* Entering, leaving, stealing                                               */
/* ------------------------------------------------------------------------- */

/* The player at the spawn point (31, 24) facing south, a car on the road
 * beside it (its outline 1.1 m away). */
E_TEST(enter_drive_and_leave)
{
    e_engine *e = start();
    e_actor *p;
    e_vehicle *v;
    int iv;
    E_REQUIRE(e != NULL);
    p = g_player();
    run(e, G_BTN_USE, 1);                       /* no car near: nothing */
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    run(e, 0, 1);

    v = spawn_car(e, 33, 24, YAW_SOUTH);
    iv = (int)(v - e_vehicle_get(e, 0));
    run(e, G_BTN_USE, 1);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    E_CHECK_EQ_INT(p->vehicle, iv);
    E_CHECK_EQ_INT(v->driver, 0);
    E_CHECK_EQ_INT(p->ctrl, E_CTRL_PLAYER);
    E_CHECK_EQ_INT(v->flags, E_VEHICLE_ACTIVE | E_VEHICLE_PERSISTENT | E_VEHICLE_LAST_DRIVEN);
    E_CHECK_EQ_INT(p->body.x, v->body.x);
    E_CHECK_EQ_INT(p->body.z, v->body.z);

    /* Drive south 2 s: the body follows, the camera follows the car. */
    run(e, 0, 1);
    run(e, E_BTN_UP, 2 * FPS);
    E_CHECK(v->body.z > FX(34));
    E_CHECK(v->speed > E_FX(10));
    E_CHECK_EQ_INT(p->body.x, v->body.x);
    E_CHECK_EQ_INT(p->body.z, v->body.z);
    E_CHECK_EQ_INT(p->heading, v->heading);
    E_CHECK_EQ_INT(p->speed, 0);
    E_CHECK(e_engine_camera(e)->pos.z < v->body.z - FX(5));   /* behind (north of) it */
    E_CHECK(e_engine_camera(e)->pos.y > v->body.y + FX(3));   /* and above */
    run(e, E_BTN_DOWN, FPS * 3 / 2);            /* stop */
    run(e, 0, FPS / 2);
    E_CHECK(abs(v->speed) < E_FX(2));

    /* Leave: on the driver's side (left of south = east). */
    run(e, G_BTN_USE, 1);
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(p->vehicle, -1);
    E_CHECK_EQ_INT(v->driver, -1);
    E_CHECK(p->body.x > v->body.x + G_VEH_HALF_W);
    E_CHECK(outline_dist(v, p) > TO_D(G_CHAR_HALF_W));
    E_CHECK(outline_dist(v, p) < TO_D(G_VEH_ENTER_DIST));
    E_CHECK_EQ_INT(p->heading, v->heading);
    /* The same press did not get it back in; the next one does. */
    run(e, 0, 2);
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    run(e, G_BTN_USE, 1);
    E_CHECK(p->flags & E_ACTOR_IN_VEHICLE);
    /* Respawn (SELECT, debug mode) takes it out of the car. */
    run(e, 0, 1);
    run(e, E_BTN_START, 1);   /* SELECT respawns in debug mode */
    run(e, E_BTN_SELECT, 1);
    run(e, E_BTN_START, 1);
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(v->driver, -1);
}

E_TEST(exit_falls_back_when_the_door_is_blocked)
{
    e_engine *e = start();
    e_vehicle *v;
    e_actor *c;
    int ic;
    E_REQUIRE(e != NULL);
    /* Heading south along the west face (x = 44) of the building x 44..50
     * z 12..18: the driver's (east) door is against the wall. */
    v = spawn_car(e, 43.0, 15, YAW_SOUTH);
    E_CHECK_EQ_INT(in_wall(e, v), 0);
    ic = e_actor_spawn(e, G_ACTOR_PLAYER, FX(41.5), FX(15), 0, E_CTRL_SCRIPT, 0);
    E_REQUIRE(e_vehicle_try_enter(e, ic) == 0);
    c = e_actor_get(e, ic);
    e_vehicle_exit(e, 0);
    E_CHECK(!(c->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK(c->body.x < v->body.x - G_VEH_HALF_W);  /* out on the west side */
    E_CHECK(outline_dist(v, c) > TO_D(G_CHAR_HALF_W));
    E_CHECK_EQ_INT(c->body.y, E_FX_FRAC(1, 4));

    /* Both doors blocked (a second car parked against the west side): out
     * behind it. */
    E_CHECK(e_vehicle_spawn(e, G_VEHICLE_CAR, FX(41.0), FX(15), YAW_SOUTH, 0) == 1);
    e_actor_place(e, c, FX(43), FX(18), 0);   /* behind car 0, nearest to it */
    E_REQUIRE(e_vehicle_try_enter(e, ic) == 0);
    e_vehicle_exit(e, 0);
    E_CHECK(!(c->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK(c->body.z < v->body.z - G_VEH_HALF_L);  /* behind (north of) it */
    E_CHECK(abs(c->body.x - v->body.x) < E_FX_FRAC(1, 10));
    /* Exiting an empty car does nothing. */
    e_vehicle_exit(e, 0);
    e_vehicle_exit(e, 7);
    E_CHECK_EQ_INT(c->vehicle, -1);
}

E_TEST(pulls_an_ai_driver_out)
{
    e_engine *e = start();
    e_actor *p, *ai;
    e_vehicle *v;
    int iai;
    E_REQUIRE(e != NULL);
    p = g_player();
    v = spawn_car(e, 33, 24, YAW_SOUTH);
    iai = e_actor_spawn(e, G_ACTOR_PLAYER, FX(35), FX(24), 0, E_CTRL_AI, 0);
    E_REQUIRE(e_vehicle_try_enter(e, iai) == 0);
    ai = e_actor_get(e, iai);
    E_CHECK(ai->flags & E_ACTOR_IN_VEHICLE);
    E_CHECK_EQ_INT(v->driver, iai);
    E_CHECK_EQ_INT(v->flags, E_VEHICLE_ACTIVE);     /* an AI does not make it persistent */
    ai->intent = intent(E_FX_FRAC(1, 4), 0, 0); /* driving off slowly */

    run(e, G_BTN_USE, 1);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    E_CHECK_EQ_INT(v->driver, 0);
    E_CHECK_EQ_INT(p->vehicle, 0);
    E_CHECK(!(ai->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(ai->vehicle, -1);
    E_CHECK_EQ_INT(ai->ctrl, E_CTRL_AI);
    E_CHECK_EQ_INT(ai->intent.move, 0);
    E_CHECK(outline_dist(v, ai) > TO_D(G_CHAR_HALF_W));
    E_CHECK(outline_dist(v, ai) < TO_D(G_VEH_ENTER_DIST));
    E_CHECK(ai->body.on_ground);

    /* The AI cannot take the player's car back. */
    E_CHECK_EQ_INT(e_vehicle_try_enter(e, iai), -1);
    E_CHECK_EQ_INT(v->driver, 0);
    /* Nor can anyone already in a car get into another one. */
    spawn_car(e, 36.5, 24, YAW_SOUTH);
    E_CHECK_EQ_INT(e_vehicle_try_enter(e, 0), -1);

    /* Removing the car with the player in it puts the player out; removing
     * a car with an AI driver removes the driver too. */
    E_CHECK_EQ_INT(e_vehicle_remove(e, 0), 1);
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK(p->flags & E_ACTOR_ACTIVE);
    E_REQUIRE(e_vehicle_try_enter(e, iai) == 1);
    E_CHECK_EQ_INT(e_vehicle_remove(e, 1), 1);
    E_CHECK(!(ai->flags & E_ACTOR_ACTIVE));
    E_CHECK_EQ_INT(e_actor_count(e), 1);
}

/* The flags, indices and bodies of every character and car agree. */
static int links_consistent(e_engine *e)
{
    int i, ok = 1;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const e_actor *c = e_actor_get(e, i);
        if (!(c->flags & E_ACTOR_ACTIVE)) continue;
        if (c->flags & E_ACTOR_IN_VEHICLE) {
            const e_vehicle *v = e_vehicle_get(e, c->vehicle);
            ok &= v != NULL && (v->flags & E_VEHICLE_ACTIVE) && v->driver == i &&
                  c->body.x == v->body.x && c->body.z == v->body.z;
        } else {
            ok &= c->vehicle == -1;
        }
    }
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        const e_vehicle *v = e_vehicle_get(e, i);
        const e_actor *d = e_actor_get(e, v->driver);
        if (d != NULL) ok &= (d->flags & E_ACTOR_IN_VEHICLE) && d->vehicle == i;
    }
    return ok;
}

E_TEST(set_player_while_driving)
{
    e_engine *e = start();
    const g_state *s = g_get_state();
    e_actor *p, *b, *c;
    e_vehicle *v, *w;
    int ib, ic;
    E_REQUIRE(e != NULL);
    p = g_player();
    v = spawn_car(e, 33, 24, YAW_SOUTH);
    run(e, G_BTN_USE, 1);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    run(e, E_BTN_UP, FPS);
    E_CHECK(v->speed > E_FX(5));

    /* Give the controls to a character on foot: the car coasts on with its
     * old driver in it (zero intent), the new player walks. */
    ib = e_actor_spawn(e, G_ACTOR_PLAYER, FX(24), FX(40), YAW_NORTH, E_CTRL_SCRIPT, 0);
    b = e_actor_get(e, ib);
    E_REQUIRE(g_set_player(ib));
    E_CHECK_EQ_INT(p->ctrl, E_CTRL_NONE);
    E_CHECK_EQ_INT(p->intent.move, 0);
    E_CHECK(p->flags & E_ACTOR_IN_VEHICLE);
    run(e, E_BTN_UP, 3 * FPS);
    E_CHECK(b->body.z < FX(30));                /* walked north */
    E_CHECK(abs(v->speed) < E_FX(1));           /* coasted to a stop */
    E_CHECK(links_consistent(e));

    /* Back to the protagonist, still in its car: UP drives it, the camera
     * targets the car. */
    E_REQUIRE(g_set_player(0));
    run(e, 0, 1);
    {
        e_fx z0 = v->body.z;
        run(e, E_BTN_UP, FPS);
        E_CHECK(v->body.z > z0 + FX(3));
        E_CHECK(abs(s->cam.focus.y - (v->body.y + G_VEH_CAM_HEIGHT)) < E_FX_FRAC(1, 10));
    }
    run(e, E_BTN_DOWN, FPS);
    run(e, 0, FPS);

    /* Take over an AI driver in its car: the player drives that car now. */
    w = spawn_car(e, 20, 44, YAW_EAST);
    ic = e_actor_spawn(e, G_ACTOR_PLAYER, FX(20), FX(42), 0, E_CTRL_AI, 0);
    E_REQUIRE(e_vehicle_try_enter(e, ic) == 1);
    c = e_actor_get(e, ic);
    E_REQUIRE(g_set_player(ic));
    run(e, E_BTN_UP, FPS);
    E_CHECK(w->body.x > FX(23));                /* ~3.5 m in 1 s from a stop */
    E_CHECK(links_consistent(e));
    /* And out of it with USE, on foot as the player. */
    run(e, G_BTN_USE, 1);
    E_CHECK(!(c->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(c->ctrl, E_CTRL_PLAYER);
    E_CHECK_EQ_INT(g_player_index(), ic);
    E_CHECK(links_consistent(e));
}

/* Random driving with several cars, a player and pedestrians: no car ever
 * ends in a wall and the links stay consistent. */
E_TEST(random_drive_stays_consistent)
{
    e_engine *e = start();
    uint32_t rng = 7u;
    int i, k, bad = 0, links = 1;
    E_REQUIRE(e != NULL);
    for (k = 0; k < 6; k++) {
        int iv = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(30 + 4 * (k % 2)), FX(4 + 9 * k), YAW_SOUTH, 0);
        int ic = e_actor_spawn(e, G_ACTOR_PLAYER, FX(30 + 4 * (k % 2)), FX(4 + 9 * k), 0, E_CTRL_SCRIPT, 0);
        E_REQUIRE(iv >= 0 && ic >= 0);
        E_REQUIRE(e_vehicle_try_enter(e, ic) == iv);
    }
    for (i = 0; i < 30 * FPS; i++) {
        for (k = 1; k <= 6; k++) {
            e_actor *c = e_actor_get(e, k);
            if ((i + k * 7) % 20 == 0) {
                rng = rng * 1103515245u + 12345u;
                c->intent = intent((e_fx)((rng >> 8) % 0x18000) - E_FX_FRAC(1, 4),
                                   (e_fx)((rng >> 12) % 0x20000) - E_FX_ONE, 0);
            }
        }
        frame(e, (i / 40) % 3 == 0 ? E_BTN_UP | E_BTN_LEFT : E_BTN_UP);
        for (k = 0; k < G_MAX_VEHICLES; k++) {
            const e_vehicle *v = e_vehicle_get(e, k);
            if (v->flags & E_VEHICLE_ACTIVE) bad += in_wall(e, v) != 0;
        }
        links &= links_consistent(e);
    }
    E_CHECK_EQ_INT(bad, 0);
    E_CHECK(links);
}

/* ------------------------------------------------------------------------- */
/* Drawing                                                                   */
/* ------------------------------------------------------------------------- */

E_TEST(cars_are_drawn)
{
    e_engine *e = start();
    const e_stats *st;
    uint32_t before;
    E_REQUIRE(e != NULL);
    run(e, 0, 1);
    st = e_get_stats(e);
    before = st->instances_drawn;
    spawn_car(e, 31, 31, YAW_SOUTH);
    spawn_car(e, 28, 34, YAW_EAST);
    run(e, 0, 1);
    st = e_get_stats(e);
    E_CHECK(st->instances_drawn >= before + 2);
}
