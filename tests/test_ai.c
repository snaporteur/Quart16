/*
 * test_ai.c - the pedestrian and driver brains and the spawner of g_ai.c
 * (task T14), on the 256 m city of data.c (sidewalks, the road graph).
 *
 * The whole game is built in by inclusion (game_unity.h), like test_city.c.
 * Until T13 lands, g_vehicle.c is a stub: g_vehicle_spawn fails and
 * g_vehicle_step does nothing. The tests that need cars place them by hand
 * in the vehicle pool ("fake cars": the slot fields written directly) and,
 * for the driving test, move them with a tiny kinematic model of their own.
 * The brains only ever see the g_vehicle.h fields, so this is what they get
 * from the real module too.
 *
 * Set E_TEST_PPM_DIR to a directory to save frames as PPM images (ai_*.ppm):
 *     E_TEST_PPM_DIR=/tmp ./build/test_ai
 */
#include "e_test.h"
#include "e_engine.h"

#include "../data.c"
#include "game_unity.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)
#define FPS 24
#define DT E_FX_FRAC(1, FPS)

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];

static void present_copy(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    memcpy(g_frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
}

static void write_ppm(const char *name)
{
    const char *dir = getenv("E_TEST_PPM_DIR");
    char path[1024];
    FILE *f;
    int i;
    if (dir == NULL) return;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if (f == NULL) return;
    fprintf(f, "P6\n%d %d\n255\n", E_SCREEN_W, E_SCREEN_H);
    for (i = 0; i < E_SCREEN_W * E_SCREEN_H; i++) {
        unsigned char rgb[3];
        rgb[0] = E_COLOR_R8(g_frame[i]);
        rgb[1] = E_COLOR_G8(g_frame[i]);
        rgb[2] = E_COLOR_B8(g_frame[i]);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static uint32_t g_prev_held;

static void frame(e_engine *e, uint32_t held)
{
    e_input in;
    in.held = held;
    in.pressed = held & ~g_prev_held;
    g_prev_held = held;
    e_update(e, &in, DT);
    e_render(e, present_copy, NULL);
}

static void run(e_engine *e, uint32_t held, int frames)
{
    int i;
    for (i = 0; i < frames; i++) frame(e, held);
}

static e_engine *start(uint32_t seed, int ai)
{
    e_engine *e;
    g_prev_held = 0;
    g_ai_seed(seed);
    g_ai_set_enabled(ai);
    e = e_init(&g_game_data);
    if (e != NULL) e_render(e, present_copy, NULL);   /* active chunks */
    return e;
}

static const e_world *world(e_engine *e)
{
    return e_engine_world(e);
}

static int cell_ground(e_engine *e, e_fx x, e_fx z)
{
    return e_world_cell_at_pos(world(e), x, z)->ground;
}

static int on_sidewalk(e_engine *e, const g_character *ch)
{
    const e_cell *c = e_world_cell_at_pos(world(e), ch->body.x, ch->body.z);
    return c->ground == DATA_GROUND_SIDEWALK && !(c->flags & E_CELL_SOLID);
}

static double dist(e_fx ax, e_fx az, e_fx bx, e_fx bz)
{
    double dx = TO_D(ax - bx), dz = TO_D(az - bz);
    return sqrt(dx * dx + dz * dz);
}

/* The sidewalk cell centre nearest to (x, z) (cell coordinates), searched
 * in growing squares. */
static void find_sidewalk(e_engine *e, double x, double z, e_fx *ox, e_fx *oz)
{
    int cx = (int)(x / 2), cz = (int)(z / 2), r, i, j;
    for (r = 0; r < 40; r++) {
        for (i = -r; i <= r; i++) {
            for (j = -r; j <= r; j++) {
                if ((abs(i) == r || abs(j) == r) &&
                    g_ai_sidewalk(world(e), cx + i, cz + j)) {
                    *ox = g_ai_centre(cx + i);
                    *oz = g_ai_centre(cz + j);
                    return;
                }
            }
        }
    }
    *ox = FX(x);
    *oz = FX(z);
}

static int spawn_walker(e_engine *e, e_fx x, e_fx z, uint8_t flags)
{
    int i = g_character_spawn(e, x, z, 0, G_CTRL_PEDESTRIAN, flags);
    if (i >= 0) g_character_get(i)->prefab = DATA_PREFAB_PEDESTRIAN;
    return i;
}

/* A car written straight into the pool (the T13 stub cannot spawn one). */
static g_vehicle *fake_car(int slot, e_fx x, e_fx z, e_angle heading, e_fx speed)
{
    g_vehicle *v = g_vehicle_get(slot);
    memset(v, 0, sizeof(*v));
    v->flags = G_VEH_ACTIVE | G_VEH_PERSISTENT;
    v->body.x = x;
    v->body.z = z;
    v->body.half_w = G_VEH_HALF_W;
    v->body.height = G_VEH_HEIGHT;
    v->body.on_ground = 1;
    v->heading = heading;
    v->speed = speed;
    v->prefab = DATA_PREFAB_CAR;
    v->driver = -1;
    v->brain.lane = G_LANE_NONE;
    v->brain.next_lane = G_LANE_NONE;
    return v;
}

/* Puts an AI driver character into a fake car. */
static g_character *fake_driver(e_engine *e, int slot)
{
    g_vehicle *v = g_vehicle_get(slot);
    int ci = g_character_spawn(e, v->body.x, v->body.z, v->heading, G_CTRL_PEDESTRIAN, 0);
    g_character *ch;
    if (ci < 0) return NULL;
    ch = g_character_get(ci);
    ch->flags |= G_CHAR_IN_VEHICLE;
    ch->vehicle = (int8_t)slot;
    v->driver = (int8_t)ci;
    v->flags = G_VEH_ACTIVE;
    return ch;
}

static void remove_fake_car(int slot)
{
    g_vehicle *v = g_vehicle_get(slot);
    g_character *d = g_character_get(v->driver);
    if (d != NULL) {
        d->flags = (uint8_t)(d->flags & ~G_CHAR_IN_VEHICLE);
        d->vehicle = -1;
        g_character_remove(v->driver);
    }
    memset(v, 0, sizeof(*v));
    v->driver = -1;
    v->brain.lane = G_LANE_NONE;
    v->brain.next_lane = G_LANE_NONE;
}

/* A car stepped by a tiny kinematic model (what g_vehicle_step will do,
 * roughly): steering eased, a turning radius of 5 m at full lock, 3 m/s^2
 * throttle, 8 m/s^2 brake, then reverse (2 m/s^2, at most 3 m/s). */
static void kinematic_step(g_vehicle *v, const g_intent *in, double dt)
{
    double steer = TO_D(v->steer), speed = TO_D(v->speed);
    double want = TO_D(in->turn), move = TO_D(in->move);
    double yaw = (double)v->heading / 65536.0 * 2 * 3.14159265358979;
    steer += (want - steer) * (dt * 6 > 1 ? 1 : dt * 6);
    if (move >= 0 && speed >= 0) speed += move * 3 * dt;
    else if (move >= 0) speed += move * 8 * dt;          /* braking a reverse */
    else if (speed > 0) speed += move * 8 * dt;          /* braking */
    else speed += move * 2 * dt;                         /* reverse */
    if (move < 0 && speed < -3) speed = -3;
    if (move >= 0 && speed < 0 && speed + 8 * dt > 0 && move > 0) speed = 0;
    speed -= speed * 0.05 * dt;
    yaw += speed * steer / 5.0 * dt;
    v->body.x += FX(-sin(yaw) * speed * dt);
    v->body.z += FX(-cos(yaw) * speed * dt);
    v->heading = (e_angle)(int32_t)floor(yaw / (2 * 3.14159265358979) * 65536.0 + 0.5);
    v->speed = FX(speed);
    v->steer = FX(steer);
}

/* ------------------------------------------------------------------------- */
/* Pedestrians                                                               */
/* ------------------------------------------------------------------------- */

/* Over many seeded runs, every AI pedestrian on foot (the hand-placed ones
 * and the spawned ones) stays on sidewalk cells, all the time. */
E_TEST(pedestrians_stay_on_sidewalks)
{
    static const double places[][2] = {
        { 120, 100 }, { 150, 100 }, { 100, 120 }, { 140, 125 }, { 110, 90 }
    };
    int seed, total_frames = 0, off = 0, walked = 0, present = 0;
    for (seed = 1; seed <= 12; seed++) {
        e_engine *e = start((uint32_t)seed * 7919u, 1);
        e_fx sx[G_MAX_CHARACTERS], sz[G_MAX_CHARACTERS];
        double far_[G_MAX_CHARACTERS];
        unsigned k;
        int f, i;
        E_REQUIRE(e != NULL);
        for (k = 0; k < E_ARRAY_COUNT(places); k++) {
            e_fx x, z;
            find_sidewalk(e, places[k][0], places[k][1], &x, &z);
            E_REQUIRE(spawn_walker(e, x, z, 0) >= 0);
        }
        for (i = 0; i < G_MAX_CHARACTERS; i++) {
            sx[i] = g_character_get(i)->body.x;
            sz[i] = g_character_get(i)->body.z;
            far_[i] = 0;
        }
        for (f = 0; f < 20 * FPS; f++) {
            frame(e, 0);
            for (i = 0; i < G_MAX_CHARACTERS; i++) {
                const g_character *ch = g_character_get(i);
                if (!g_ai_is_walker(ch)) continue;
                total_frames++;
                if (dist(ch->body.x, ch->body.z, sx[i], sz[i]) > far_[i])
                    far_[i] = dist(ch->body.x, ch->body.z, sx[i], sz[i]);
                if (!on_sidewalk(e, ch)) {
                    if (off < 5) {
                        printf("  off the sidewalk: seed %d frame %d char %d at %.2f %.2f mode %d\n",
                               seed, f, i, TO_D(ch->body.x), TO_D(ch->body.z), ch->brain.mode);
                    }
                    off++;
                }
            }
        }
        /* They walked (not only stood): the ones still there went more than
         * 4 m from their start at some point. */
        for (i = 1; i <= (int)E_ARRAY_COUNT(places); i++) {
            const g_character *ch = g_character_get(i);
            if (!g_ai_is_walker(ch)) continue;
            present++;
            if (far_[i] > 4) walked++;
        }
    }
    printf("  %d pedestrian-frames, %d off the sidewalk, %d of %d walkers went > 4 m away\n",
           total_frames, off, walked, present);
    E_CHECK_EQ_INT(off, 0);
    E_CHECK(present >= 30);
    E_CHECK(walked * 10 >= present * 9);
}

/* A car placed next to a pedestrian makes it run away; it calms down once
 * the car is gone. The player on foot close to it too. */
E_TEST(pedestrian_flees_from_a_car_and_the_player)
{
    e_engine *e = start(42, 1);
    g_character *ch;
    e_fx x, z;
    double d0, d1;
    int i, ran = 0;
    E_REQUIRE(e != NULL);
    find_sidewalk(e, 120, 100, &x, &z);
    i = spawn_walker(e, x, z, 0);
    E_REQUIRE(i >= 0);
    ch = g_character_get(i);
    run(e, 0, FPS);
    E_CHECK(ch->brain.mode != G_AI_PED_FLEE);

    /* A car 3 m away, standing. */
    fake_car(0, ch->body.x + FX(3), ch->body.z, 0, 0);
    d0 = dist(ch->body.x, ch->body.z, g_vehicle_get(0)->body.x, g_vehicle_get(0)->body.z);
    for (i = 0; i < FPS; i++) {
        frame(e, 0);
        ran |= (ch->intent.buttons & G_INTENT_RUN) != 0;
    }
    d1 = dist(ch->body.x, ch->body.z, g_vehicle_get(0)->body.x, g_vehicle_get(0)->body.z);
    printf("  car: %.2f m -> %.2f m after 1 s, mode %d, speed %.2f m/s\n", d0, d1,
           ch->brain.mode, TO_D(ch->speed));
    E_CHECK_EQ_INT(ch->brain.mode, G_AI_PED_FLEE);
    E_CHECK(ran);
    E_CHECK(d1 > d0 + 1.0);
    E_CHECK(on_sidewalk(e, ch));

    /* Car gone: calm again within the flee time and a think. */
    remove_fake_car(0);
    run(e, 0, 5 * FPS);
    E_CHECK(ch->brain.mode != G_AI_PED_FLEE);
    E_CHECK(!(ch->intent.buttons & G_INTENT_RUN));

    /* The player on foot, 1.5 m away. */
    g_place(e, ch->body.x + FX(1.5), ch->body.z, 0);
    run(e, 0, FPS / 2);
    E_CHECK_EQ_INT(ch->brain.mode, G_AI_PED_FLEE);
}

/* A pedestrian put on the road (a driver thrown out of its car) walks back
 * to the sidewalk. */
E_TEST(pedestrian_off_the_sidewalk_goes_back)
{
    e_engine *e = start(5, 1);
    g_character *ch;
    e_fx x, z;
    int i, f, back = -1;
    E_REQUIRE(e != NULL);
    find_sidewalk(e, 120, 100, &x, &z);
    /* The nearest road cell to that sidewalk, within 3 cells. */
    for (i = 1; i <= 3 && back < 0; i++) {
        if (cell_ground(e, x + i * E_CELL_SIZE, z) == DATA_GROUND_ROAD) { x += i * E_CELL_SIZE; back = 0; }
        else if (cell_ground(e, x - i * E_CELL_SIZE, z) == DATA_GROUND_ROAD) { x -= i * E_CELL_SIZE; back = 0; }
        else if (cell_ground(e, x, z + i * E_CELL_SIZE) == DATA_GROUND_ROAD) { z += i * E_CELL_SIZE; back = 0; }
        else if (cell_ground(e, x, z - i * E_CELL_SIZE) == DATA_GROUND_ROAD) { z -= i * E_CELL_SIZE; back = 0; }
    }
    E_REQUIRE(back == 0);
    i = spawn_walker(e, x, z, 0);
    E_REQUIRE(i >= 0);
    ch = g_character_get(i);
    back = -1;
    for (f = 0; f < 6 * FPS && back < 0; f++) {
        frame(e, 0);
        if (on_sidewalk(e, ch)) back = f;
    }
    printf("  back on the sidewalk after %.2f s\n", (double)back / FPS);
    E_CHECK(back >= 0);
    run(e, 0, 5 * FPS);
    E_CHECK(on_sidewalk(e, ch));
}

/* ------------------------------------------------------------------------- */
/* Spawner                                                                   */
/* ------------------------------------------------------------------------- */

/* The player walks around the city for 90 s. The pools never overflow (the
 * spawner keeps G_AI_FREE_CHARS free), new pedestrians appear out of view
 * and farther than G_AI_SPAWN_MIN_DIST, on sidewalks; a persistent character
 * far away and the player are never despawned; far pedestrians are. */
E_TEST(spawner_limits_and_distances)
{
    e_engine *e = start(1234, 1);
    int persistent, f, i, spawned = 0, bad_place = 0, max_walkers = 0, despawned = 0;
    int was_active[G_MAX_CHARACTERS];
    const g_character *p;
    e_fx x, z;
    E_REQUIRE(e != NULL);
    p = g_player();
    find_sidewalk(e, 40, 40, &x, &z);    /* ~100 m from the spawn */
    persistent = spawn_walker(e, x, z, G_CHAR_PERSISTENT);
    E_REQUIRE(persistent >= 0);
    for (i = 0; i < G_MAX_CHARACTERS; i++) was_active[i] = (g_character_get(i)->flags & G_CHAR_ACTIVE) != 0;

    for (f = 0; f < 90 * FPS; f++) {
        /* Walk, turning now and then (a square-ish loop). */
        uint32_t held = E_BTN_UP | E_BTN_A;
        e_view view;
        int walkers = 0;
        if ((f / (6 * FPS)) % 2 == 1 && (f % (6 * FPS)) < FPS / 2) held |= E_BTN_LEFT;
        e_view_setup(&view, e_engine_camera(e));    /* the camera the spawner sees */
        frame(e, held);
        E_REQUIRE(g_character_count() <= G_MAX_CHARACTERS - G_AI_FREE_CHARS);
        E_REQUIRE(g_player() == p && (p->flags & G_CHAR_ACTIVE) && p->ctrl == G_CTRL_PLAYER);
        E_REQUIRE(g_character_get(persistent)->flags & G_CHAR_ACTIVE);
        for (i = 0; i < G_MAX_CHARACTERS; i++) {
            const g_character *ch = g_character_get(i);
            int active = (ch->flags & G_CHAR_ACTIVE) != 0;
            if (active && !was_active[i]) {
                double d = dist(ch->body.x, ch->body.z, view.pos.x, view.pos.z);
                spawned++;
                if (d < TO_D(G_AI_SPAWN_MIN_DIST) - 0.01 || d > TO_D(G_AI_SPAWN_MAX_DIST) + 0.01 ||
                    e_view_sphere_visible(&view, e_v3(ch->body.x, ch->body.y + E_FX(1), ch->body.z),
                                          E_FX(1)) ||
                    !on_sidewalk(e, ch)) {
                    bad_place++;
                }
            }
            if (!active && was_active[i]) despawned++;
            was_active[i] = active;
            if (g_ai_owned_walker(ch)) walkers++;
        }
        if (walkers > max_walkers) max_walkers = walkers;
        E_REQUIRE(walkers <= G_AI_PEDESTRIANS);
    }
    printf("  %d spawned, %d despawned, at most %d walkers, %d badly placed; player at %.0f %.0f\n",
           spawned, despawned, max_walkers, bad_place, TO_D(p->body.x), TO_D(p->body.z));
    E_CHECK(spawned >= G_AI_PEDESTRIANS);
    E_CHECK_EQ_INT(max_walkers, G_AI_PEDESTRIANS);
    E_CHECK(despawned > 0);
    E_CHECK_EQ_INT(bad_place, 0);
}

/* With the stub vehicle module no car spawns, and nothing breaks; the
 * despawn never takes a car the player drives or a persistent one. */
E_TEST(spawner_keeps_player_and_persistent_cars)
{
    e_engine *e = start(99, 1);
    g_character *p;
    E_REQUIRE(e != NULL);
    p = g_player();
    /* A persistent car 100 m away and the player in a (fake) car. */
    fake_car(1, FX(40), FX(40), 0, 0);
    fake_car(2, p->body.x, p->body.z, p->heading, 0);
    g_vehicle_get(2)->flags = G_VEH_ACTIVE;            /* not persistent */
    g_vehicle_get(2)->driver = (int8_t)g_get_state()->player;
    p->flags |= G_CHAR_IN_VEHICLE;
    p->vehicle = 2;
    run(e, 0, 30 * FPS);
    E_CHECK(g_vehicle_get(1)->flags & G_VEH_ACTIVE);
    E_CHECK(g_vehicle_get(2)->flags & G_VEH_ACTIVE);
    E_CHECK(p->flags & G_CHAR_ACTIVE);
    E_CHECK_EQ_INT(g_vehicle_get(2)->driver, g_get_state()->player);
    /* The player's car was never driven by the AI. */
    E_CHECK_EQ_INT(g_vehicle_get(2)->brain.mode, G_AI_DRV_NEW);
}

/* ------------------------------------------------------------------------- */
/* Drivers                                                                   */
/* ------------------------------------------------------------------------- */

/* The longest lane of the city. */
static int long_lane(void)
{
    int i, best = 0;
    for (i = 1; i < e_road_lane_count(&g_game_data); i++) {
        if (e_road_lane_length(&g_game_data, i) > e_road_lane_length(&g_game_data, best)) best = i;
    }
    return best;
}

/* On a straight lane: throttle from rest, no steering when aligned, steering
 * back towards the lane when off it, no throttle at cruise speed, braking
 * behind a stopped car and for a pedestrian ahead; nothing when far. */
E_TEST(driver_intents_on_a_straight_lane)
{
    e_engine *e = start(7, 0);
    int lane = long_lane();
    e_road_lane_info info;
    g_vehicle *v;
    g_character *d;
    e_fx x, z, ox, oz;
    e_angle h;
    int ped;
    E_REQUIRE(e != NULL);
    e_road_lane_info_get(&g_game_data, lane, &info);
    printf("  lane %d: %.1f m, heading %u\n", lane, TO_D(info.length), (unsigned)info.heading);
    E_REQUIRE(info.length > E_FX(40));
    e_road_lane_point(&g_game_data, lane, E_FX(5), &x, &z, &h);
    v = fake_car(0, x, z, h, 0);
    d = fake_driver(e, 0);
    E_REQUIRE(d != NULL);

    g_ai_drive(e, v, d);
    E_CHECK_EQ_INT(v->brain.mode, G_AI_DRV_LANE);
    E_CHECK_EQ_INT(v->brain.lane, lane);
    E_CHECK(d->intent.move > E_FX_FRAC(1, 2));
    E_CHECK(e_fxabs(d->intent.turn) < E_FX_FRAC(1, 20));

    /* 1 m to the right of the lane (right = (-dz, dx) rotated: forward
     * (dx, dz), right (-dz, dx) in X east Z south): steer left (+). */
    v->body.x = x - info.dz;
    v->body.z = z + info.dx;
    g_ai_drive(e, v, d);
    E_CHECK(d->intent.turn > 0);
    v->body.x = x + info.dz;
    v->body.z = z - info.dx;
    g_ai_drive(e, v, d);
    E_CHECK(d->intent.turn < 0);
    /* Heading 20 degrees to the left: steer right. */
    v->body.x = x;
    v->body.z = z;
    v->heading = (e_angle)(h + E_ANGLE_DEG(20));
    g_ai_drive(e, v, d);
    E_CHECK(d->intent.turn < -E_FX_FRAC(1, 2));
    v->heading = h;

    /* At cruise speed: hold. */
    v->speed = G_AI_CAR_CRUISE;
    g_ai_drive(e, v, d);
    E_CHECK(e_fxabs(d->intent.move) < E_FX_FRAC(1, 10));

    /* A stopped car 9 m ahead in the lane: brake. 30 m ahead: no brake. */
    e_road_lane_point(&g_game_data, lane, E_FX(14), &ox, &oz, NULL);
    fake_car(1, ox, oz, h, 0);
    v->speed = E_FX(6);
    g_ai_drive(e, v, d);
    E_CHECK_EQ_INT(d->intent.move, -E_FX_ONE);
    e_road_lane_point(&g_game_data, lane, E_FX(35), &ox, &oz, NULL);
    g_vehicle_get(1)->body.x = ox;
    g_vehicle_get(1)->body.z = oz;
    g_ai_drive(e, v, d);
    E_CHECK(d->intent.move >= 0);
    /* A car in the other lane (4 m to the left), 9 m ahead: no brake. */
    e_road_lane_point(&g_game_data, lane, E_FX(14), &ox, &oz, NULL);
    g_vehicle_get(1)->body.x = ox + 4 * info.dz;
    g_vehicle_get(1)->body.z = oz - 4 * info.dx;
    g_ai_drive(e, v, d);
    E_CHECK(d->intent.move >= 0);
    remove_fake_car(1);

    /* A pedestrian 5 m ahead: brake; stopped: no reverse. */
    e_road_lane_point(&g_game_data, lane, E_FX(10), &ox, &oz, NULL);
    ped = g_character_spawn(e, ox, oz, 0, G_CTRL_SCRIPT, 0);
    E_REQUIRE(ped >= 0);
    g_ai_drive(e, v, d);
    E_CHECK_EQ_INT(d->intent.move, -E_FX_ONE);
    v->speed = 0;
    g_ai_drive(e, v, d);
    E_CHECK_EQ_INT(d->intent.move, 0);
    g_character_remove(ped);
}

/* Driving with the kinematic model for 3 minutes (8 seeds): the car follows
 * lanes through many nodes (random exits, left and right turns, three-point
 * turns at dead ends), never leaves the road cells, and is slow in turns. */
E_TEST(driver_follows_lanes_through_nodes)
{
    int seed, worst_off = 0, total_lanes = 0, turns_fast = 0, turns = 0, uturns = 0;
    for (seed = 1; seed <= 8; seed++) {
        e_engine *e = start((uint32_t)seed * 31u, 0);
        int lane = (seed * 37) % e_road_lane_count(&g_game_data);
        e_fx x, z;
        e_angle h;
        g_vehicle *v;
        g_character *d;
        int f, off = 0, lanes = 0, last = -1, prev_mode = 0;
        E_REQUIRE(e != NULL);
        e_road_lane_point(&g_game_data, lane, E_FX(2), &x, &z, &h);
        v = fake_car(0, x, z, h, 0);
        d = fake_driver(e, 0);
        E_REQUIRE(d != NULL);
        for (f = 0; f < 180 * FPS; f++) {
            if (f % 6 == 0) g_ai_drive(e, v, d);    /* 4 thinks per second */
            kinematic_step(v, &d->intent, 1.0 / FPS);
            if (cell_ground(e, v->body.x, v->body.z) != DATA_GROUND_ROAD) {
                if (off == 0) {
                    e_road_lane_info a, b;
                    e_road_lane_info_get(&g_game_data, v->brain.lane, &a);
                    e_road_lane_info_get(&g_game_data, v->brain.next_lane, &b);
                    printf("  off road at %.1f %.1f mode %d lane %d (%.1f %.1f -> %.1f %.1f) next %d (%.1f %.1f -> %.1f %.1f) turn %d speed %.1f\n",
                           TO_D(v->body.x), TO_D(v->body.z), v->brain.mode, v->brain.lane,
                           TO_D(a.x0), TO_D(a.z0), TO_D(a.x1), TO_D(a.z1), v->brain.next_lane,
                           TO_D(b.x0), TO_D(b.z0), TO_D(b.x1), TO_D(b.z1),
                           (int)e_road_turn(&g_game_data, v->brain.lane, v->brain.next_lane), TO_D(v->speed));
                }
                off++;
            }
            if (prev_mode == G_AI_DRV_UTURN && v->brain.mode == G_AI_DRV_LANE) uturns++;
            prev_mode = v->brain.mode;
            if (v->brain.lane != last) {
                last = v->brain.lane;
                lanes++;
            }
            if (v->brain.mode == G_AI_DRV_NODE &&
                e_road_turn(&g_game_data, v->brain.lane, v->brain.next_lane) != E_ROAD_STRAIGHT) {
                turns++;
                if (v->speed > G_AI_CAR_TURN_SPEED + E_FX(1)) turns_fast++;
            }
        }
        printf("  seed %d: %d lanes, %d frames off the road, at %.1f %.1f\n", seed, lanes, off,
               TO_D(v->body.x), TO_D(v->body.z));
        if (off > worst_off) worst_off = off;
        total_lanes += lanes;
    }
    printf("  turning frames %d, too fast %d; %d three-point turns done\n", turns, turns_fast,
           uturns);
    E_CHECK_EQ_INT(worst_off, 0);
    E_CHECK(total_lanes >= 8 * 10);
    E_CHECK(uturns > 0);
    E_CHECK(turns > 0);
    E_CHECK(turns_fast * 10 <= turns);
}

/* Two cars on one lane: the follower stops behind the leader that stands. */
E_TEST(driver_stops_behind_a_car)
{
    e_engine *e = start(3, 0);
    int lane = long_lane();
    e_fx x, z, lx, lz;
    e_angle h;
    g_vehicle *v;
    g_character *d;
    int f;
    double gap;
    E_REQUIRE(e != NULL);
    e_road_lane_point(&g_game_data, lane, E_FX(2), &x, &z, &h);
    e_road_lane_point(&g_game_data, lane, E_FX(35), &lx, &lz, NULL);
    v = fake_car(0, x, z, h, 0);
    d = fake_driver(e, 0);
    fake_car(1, lx, lz, h, 0);
    E_REQUIRE(d != NULL);
    for (f = 0; f < 15 * FPS; f++) {
        if (f % 6 == 0) g_ai_drive(e, v, d);
        kinematic_step(v, &d->intent, 1.0 / FPS);
    }
    gap = dist(v->body.x, v->body.z, lx, lz) - 2 * TO_D(G_VEH_HALF_L);
    printf("  stopped %.2f m behind (bumper to bumper), speed %.2f\n", gap, TO_D(v->speed));
    E_CHECK(gap > 0.5 && gap < 6.0);
    E_CHECK(v->speed < E_FX_FRAC(1, 4));
}

/* ------------------------------------------------------------------------- */
/* Scripted run                                                              */
/* ------------------------------------------------------------------------- */

/* 2 minutes of the game at 24 fps, the player walking around: no AI
 * pedestrian is stuck against a wall (wants to walk, does not move) for
 * more than 3 s, and none ever stands inside a wall. */
E_TEST(two_minutes_nobody_stuck)
{
    e_engine *e = start(2024, 1);
    e_fx lx[G_MAX_CHARACTERS], lz[G_MAX_CHARACTERS];
    int stuck_s[G_MAX_CHARACTERS], was[G_MAX_CHARACTERS];
    int f, i, worst = 0, inside = 0, seen = 0;
    E_REQUIRE(e != NULL);
    memset(stuck_s, 0, sizeof(stuck_s));
    memset(was, 0, sizeof(was));
    for (f = 0; f < 120 * FPS; f++) {
        uint32_t held = E_BTN_UP;
        if ((f / (5 * FPS)) % 3 == 2 && (f % (5 * FPS)) < FPS / 2) held |= E_BTN_RIGHT;
        frame(e, held);
        for (i = 0; i < G_MAX_CHARACTERS; i++) {
            const g_character *ch = g_character_get(i);
            const e_cell *c;
            if (!g_ai_is_walker(ch)) {
                was[i] = 0;
                continue;
            }
            c = e_world_cell_at_pos(world(e), ch->body.x, ch->body.z);
            if ((c->flags & E_CELL_SOLID) && e_cell_top(c) > ch->body.y + E_STEP_MAX) inside++;
            if (f % FPS == 0) {
                if (was[i] && ch->intent.move > 0 &&
                    dist(ch->body.x, ch->body.z, lx[i], lz[i]) < 0.3) {
                    stuck_s[i]++;
                    if (stuck_s[i] > worst) worst = stuck_s[i];
                } else {
                    stuck_s[i] = 0;
                }
                if (!was[i]) seen++;
                was[i] = 1;
                lx[i] = ch->body.x;
                lz[i] = ch->body.z;
            }
        }
        if (f == 40 * FPS) write_ppm("ai_walk_40s.ppm");
    }
    printf("  %d pedestrians seen, longest stuck %d s, %d frames inside a wall\n", seen, worst,
           inside);
    E_CHECK(seen >= G_AI_PEDESTRIANS);
    E_CHECK(worst <= 3);
    E_CHECK_EQ_INT(inside, 0);
}

/* ------------------------------------------------------------------------- */
/* Cost and pictures                                                         */
/* ------------------------------------------------------------------------- */

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* Full pools (6 pedestrians on sidewalks, 4 fake cars with AI drivers on
 * lanes, the player): the host time of g_ai_update against a whole frame
 * (e_update + e_render). Also writes ai_*.ppm pictures of pedestrians. */
E_TEST(cost_with_full_pools)
{
    e_engine *e = start(77, 1);
    const g_character *p;
    e_camera *cam;
    int i, n = 0, reps = 2000;
    double t0, t_ai, t_frame;
    E_REQUIRE(e != NULL);
    p = g_player();
    /* Pedestrians on the sidewalks around the player, in view. */
    for (i = 0; i < 6; i++) {
        e_fx x, z;
        find_sidewalk(e, TO_D(p->body.x) + 6 + 3 * i, TO_D(p->body.z) + (i % 2 ? 5 : -5), &x, &z);
        if (spawn_walker(e, x, z, 0) >= 0) n++;
    }
    /* Four cars with drivers on lanes nearby. */
    for (i = 0; i < 4; i++) {
        e_fx along = 0, x, z;
        e_angle h;
        int lane = e_road_nearest_lane(&g_game_data, p->body.x + FX(10 * i), p->body.z,
                                       (e_angle)(i % 2 ? E_ANGLE_3QUARTER : E_ANGLE_QUARTER),
                                       E_FX(20), &along);
        if (lane < 0) continue;
        e_road_lane_point(&g_game_data, lane, along, &x, &z, &h);
        fake_car(4 + i, x, z, h, E_FX(5));
        fake_driver(e, 4 + i);
    }
    printf("  pool: %d characters, %d pedestrians placed\n", g_character_count(), n);
    E_CHECK(g_character_count() >= 11);

    /* Look at them from above the road, 12 m up and south of the player. */
    run(e, 0, 3 * FPS);
    g_get_state()->debug = 1;
    cam = e_engine_camera(e);
    cam->pos = e_v3(p->body.x + FX(10), p->body.y + FX(12), p->body.z + FX(12));
    e_camera_look_at(cam, e_v3(p->body.x + FX(12), p->body.y, p->body.z - FX(2)));
    frame(e, 0);
    write_ppm("ai_sidewalks_a.ppm");
    run(e, 0, 2 * FPS);
    write_ppm("ai_sidewalks_b.ppm");
    g_get_state()->debug = 0;

    t0 = now_s();
    for (i = 0; i < reps; i++) frame(e, 0);
    t_frame = (now_s() - t0) / reps;
    t0 = now_s();
    for (i = 0; i < reps; i++) g_ai_update(e, DT);
    t_ai = (now_s() - t0) / reps;
    printf("  host: frame %.1f us, g_ai_update %.2f us (%.2f%% of the frame); "
           "g_ai static RAM %u B\n",
           t_frame * 1e6, t_ai * 1e6, 100.0 * t_ai / t_frame,
           (unsigned)(sizeof(g_ai_s) + sizeof(g_ai_seed_value) + sizeof(g_ai_enabled)));
    E_CHECK(t_ai < t_frame * 0.10);
}
