/*
 * test_ai.c - the pedestrian and driver brains and the spawner of the engine
 * (e_ai.h) with the demo's settings, on the 256 m city of data.c (sidewalks,
 * the road graph).
 *
 * The whole game is built in by inclusion (game_unity.h), like test_city.c,
 * with the real cars. The driver tests that run with the AI
 * off (e_ai_set_enabled) step their cars themselves: e_ai_drive 4 times per
 * second and e_vehicle_step every frame (drive_frame).
 *
 * Set E_TEST_PPM_DIR to a directory to save frames as PPM images (ai_*.ppm):
 *     E_TEST_PPM_DIR=/tmp ./build/test_ai
 */
#include "e_test.h"
#include "e_engine.h"

#include "city/data.c"
#include "game_unity.h"
#include "e_roads.h"
#include "e_ai_internal.h"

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
    g_cutscene_set_intro(0);
    e = e_init(&g_game_data);
    e_ai_seed(e, seed);
    e_ai_set_enabled(e, ai);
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

static int on_sidewalk(e_engine *e, const e_actor *ch)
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
                    e_ai_walkable(e, cx + i, cz + j)) {
                    *ox = e_ai_cell_centre(cx + i);
                    *oz = e_ai_cell_centre(cz + j);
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
    int i = e_actor_spawn(e, G_ACTOR_PLAYER, x, z, 0, E_CTRL_AI, flags);
    if (i >= 0) e_actor_get(e, i)->prefab = DATA_PREFAB_PEDESTRIAN;
    return i;
}

/* A real car (e_vehicle_spawn) at (x, z), rolling at `speed`. Returns its
 * index (required to succeed). */
static int car(e_engine *e, e_fx x, e_fx z, e_angle heading, e_fx speed, uint8_t flags)
{
    int vi = e_vehicle_spawn(e, G_VEHICLE_CAR, x, z, heading, flags);
    E_REQUIRE(vi >= 0);
    e_vehicle_get(e, vi)->speed = speed;
    return vi;
}

/* A new AI driver character that gets into car vi through
 * e_vehicle_try_enter, as the spawner does. */
static e_actor *driver_for(e_engine *e, int vi)
{
    e_vehicle *v = e_vehicle_get(e, vi);
    int ci = e_actor_spawn(e, G_ACTOR_PLAYER, v->body.x, v->body.z, v->heading, E_CTRL_AI, 0);
    E_REQUIRE(ci >= 0);
    e_actor_get(e, ci)->prefab = DATA_PREFAB_PEDESTRIAN;
    E_REQUIRE(e_vehicle_try_enter(e, ci) == vi);
    return e_actor_get(e, ci);
}

/* One frame of an AI car driven outside g_update (the AI is off in those
 * tests): a decision every 6 frames (4 per second, as the round robin
 * with a dozen brains at 24 fps), the real e_vehicle_step every frame. */
static void drive_frame(e_engine *e, int vi, int f)
{
    e_vehicle *v = e_vehicle_get(e, vi);
    e_actor *d = e_actor_get(e, v->driver);
    static const e_intent none = { 0, 0, 0, 0 };
    if (d != NULL && f % 6 == 0) e_ai_drive(e, v, d);
    e_vehicle_step(e, v, d != NULL ? &d->intent : &none, DT);
}

/* 1 for a walker the spawner owns. */
static int owned_walker(const e_actor *ch)
{
    return e_ai_is_walker(ch) && e_actor_can_despawn(ch);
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
            sx[i] = e_actor_get(e, i)->body.x;
            sz[i] = e_actor_get(e, i)->body.z;
            far_[i] = 0;
        }
        for (f = 0; f < 20 * FPS; f++) {
            frame(e, 0);
            for (i = 0; i < G_MAX_CHARACTERS; i++) {
                const e_actor *ch = e_actor_get(e, i);
                if (!e_ai_is_walker(ch)) continue;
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
            const e_actor *ch = e_actor_get(e, i);
            if (!e_ai_is_walker(ch)) continue;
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
    e_actor *ch;
    e_fx x, z;
    double d0, d1;
    int i, vi, ran = 0;
    E_REQUIRE(e != NULL);
    find_sidewalk(e, 120, 100, &x, &z);
    i = spawn_walker(e, x, z, 0);
    E_REQUIRE(i >= 0);
    ch = e_actor_get(e, i);
    run(e, 0, FPS);
    E_CHECK(ch->brain.mode != E_AI_WALK_FLEE);

    /* A car 3 m away, standing. */
    vi = car(e, ch->body.x + FX(3), ch->body.z, 0, 0, E_VEHICLE_PERSISTENT);
    d0 = dist(ch->body.x, ch->body.z, e_vehicle_get(e, vi)->body.x, e_vehicle_get(e, vi)->body.z);
    for (i = 0; i < FPS; i++) {
        frame(e, 0);
        ran |= (ch->intent.buttons & E_INTENT_RUN) != 0;
    }
    d1 = dist(ch->body.x, ch->body.z, e_vehicle_get(e, vi)->body.x, e_vehicle_get(e, vi)->body.z);
    printf("  car: %.2f m -> %.2f m after 1 s, mode %d, speed %.2f m/s\n", d0, d1,
           ch->brain.mode, TO_D(ch->speed));
    E_CHECK_EQ_INT(ch->brain.mode, E_AI_WALK_FLEE);
    E_CHECK(ran);
    E_CHECK(d1 > d0 + 1.0);
    E_CHECK(on_sidewalk(e, ch));

    /* Car gone: calm again within the flee time and a think. */
    e_vehicle_remove(e, vi);
    run(e, 0, 5 * FPS);
    E_CHECK(ch->brain.mode != E_AI_WALK_FLEE);
    E_CHECK(!(ch->intent.buttons & E_INTENT_RUN));

    /* The player on foot, 1.5 m away. */
    g_place(e, ch->body.x + FX(1.5), ch->body.z, 0);
    run(e, 0, FPS / 2);
    E_CHECK_EQ_INT(ch->brain.mode, E_AI_WALK_FLEE);
}

/* A pedestrian put on the road (a driver thrown out of its car) walks back
 * to the sidewalk. */
E_TEST(pedestrian_off_the_sidewalk_goes_back)
{
    e_engine *e = start(5, 1);
    e_actor *ch;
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
    ch = e_actor_get(e, i);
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
    const e_actor *p;
    e_fx x, z;
    E_REQUIRE(e != NULL);
    p = g_player();
    find_sidewalk(e, 40, 40, &x, &z);    /* ~100 m from the spawn */
    persistent = spawn_walker(e, x, z, E_ACTOR_PERSISTENT);
    E_REQUIRE(persistent >= 0);
    for (i = 0; i < G_MAX_CHARACTERS; i++) was_active[i] = (e_actor_get(e, i)->flags & E_ACTOR_ACTIVE) != 0;

    for (f = 0; f < 90 * FPS; f++) {
        /* Walk, turning now and then (a square-ish loop). */
        uint32_t held = E_BTN_UP | E_BTN_A;
        e_view view;
        int walkers = 0;
        if ((f / (6 * FPS)) % 2 == 1 && (f % (6 * FPS)) < FPS / 2) held |= E_BTN_LEFT;
        e_view_setup(&view, e_engine_camera(e));    /* the camera the spawner sees */
        frame(e, held);
        E_REQUIRE(e_actor_count(e) <= G_MAX_CHARACTERS - G_AI_FREE_CHARS);
        E_REQUIRE(g_player() == p && (p->flags & E_ACTOR_ACTIVE) && p->ctrl == E_CTRL_PLAYER);
        E_REQUIRE(e_actor_get(e, persistent)->flags & E_ACTOR_ACTIVE);
        for (i = 0; i < G_MAX_CHARACTERS; i++) {
            const e_actor *ch = e_actor_get(e, i);
            int active = (ch->flags & E_ACTOR_ACTIVE) != 0;
            if (active && !was_active[i] && e_ai_is_walker(ch)) {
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
            was_active[i] = active && e_ai_is_walker(ch);
            if (owned_walker(ch)) walkers++;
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

/* A lane point at least `min_d` metres from (x, z). */
static void far_lane_point(e_fx x, e_fx z, double min_d, e_fx *ox, e_fx *oz, e_angle *h)
{
    int i;
    for (i = 0; i < e_road_lane_count(&g_game_data); i++) {
        e_fx len = e_road_lane_length(&g_game_data, i);
        e_road_lane_point(&g_game_data, i, len / 2, ox, oz, h);
        if (dist(*ox, *oz, x, z) > min_d) return;
    }
}

/* The despawn never takes a persistent car, the car the player drives, nor
 * the one the player left last (E_VEHICLE_LAST_DRIVEN), however far. */
E_TEST(spawner_keeps_player_and_persistent_cars)
{
    e_engine *e = start(99, 1);
    e_actor *p;
    int pi, far_car, own;
    e_fx x, z;
    e_angle h;
    E_REQUIRE(e != NULL);
    p = g_player();
    pi = g_player_index();
    far_lane_point(p->body.x, p->body.z, 80, &x, &z, &h);
    far_car = car(e, x, z, h, 0, E_VEHICLE_PERSISTENT);
    own = car(e, p->body.x, p->body.z, p->heading, 0, 0);
    E_REQUIRE(e_vehicle_try_enter(e, pi) == own);
    run(e, 0, 30 * FPS);
    E_CHECK(e_vehicle_get(e, far_car)->flags & E_VEHICLE_ACTIVE);
    E_CHECK(e_vehicle_get(e, own)->flags & E_VEHICLE_ACTIVE);
    E_CHECK_EQ_INT(e_vehicle_get(e, own)->driver, pi);
    /* The player's car was never driven by the AI. */
    E_CHECK_EQ_INT(e_vehicle_get(e, own)->brain.mode, E_AI_DRIVE_NEW);

    /* Out of the car, then 80 m away: the car stays. */
    e_vehicle_exit(e, own);
    E_CHECK(e_vehicle_get(e, own)->flags & E_VEHICLE_LAST_DRIVEN);
    g_place(e, x, z, h);
    run(e, 0, 40 * FPS);
    E_CHECK(e_vehicle_get(e, own)->flags & E_VEHICLE_ACTIVE);
    E_CHECK(e_vehicle_get(e, far_car)->flags & E_VEHICLE_ACTIVE);
    E_CHECK(p->flags & E_ACTOR_ACTIVE);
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
    e_vehicle *v;
    e_actor *d;
    e_fx x, z, ox, oz;
    e_angle h;
    int ped, vi, other;
    E_REQUIRE(e != NULL);
    e_road_lane_info_get(&g_game_data, lane, &info);
    printf("  lane %d: %.1f m, heading %u\n", lane, TO_D(info.length), (unsigned)info.heading);
    E_REQUIRE(info.length > E_FX(40));
    e_road_lane_point(&g_game_data, lane, E_FX(5), &x, &z, &h);
    vi = car(e, x, z, h, 0, 0);
    v = e_vehicle_get(e, vi);
    d = driver_for(e, vi);

    e_ai_drive(e, v, d);
    E_CHECK_EQ_INT(v->brain.mode, E_AI_DRIVE_LANE);
    E_CHECK_EQ_INT(v->brain.lane, lane);
    E_CHECK(d->intent.move > E_FX_FRAC(1, 2));
    E_CHECK(e_fxabs(d->intent.turn) < E_FX_FRAC(1, 20));

    /* 1 m to the right of the lane (right = (-dz, dx) rotated: forward
     * (dx, dz), right (-dz, dx) in X east Z south): steer left (+). */
    v->body.x = x - info.dz;
    v->body.z = z + info.dx;
    e_ai_drive(e, v, d);
    E_CHECK(d->intent.turn > 0);
    v->body.x = x + info.dz;
    v->body.z = z - info.dx;
    e_ai_drive(e, v, d);
    E_CHECK(d->intent.turn < 0);
    /* Heading 20 degrees to the left: steer right. */
    v->body.x = x;
    v->body.z = z;
    v->heading = (e_angle)(h + E_ANGLE_DEG(20));
    e_ai_drive(e, v, d);
    E_CHECK(d->intent.turn < -E_FX_FRAC(1, 2));
    v->heading = h;

    /* At cruise speed: ask for the cruise speed (move > 0 is a fraction of
     * the top speed for e_vehicle_step). */
    v->speed = G_AI_CAR_CRUISE;
    e_ai_drive(e, v, d);
    E_CHECK_EQ_INT(d->intent.move, e_fxdiv(G_AI_CAR_CRUISE, G_VEH_MAX_SPEED));

    /* A stopped car 9 m ahead in the lane: brake. 30 m ahead: no brake. */
    e_road_lane_point(&g_game_data, lane, E_FX(14), &ox, &oz, NULL);
    other = car(e, ox, oz, h, 0, 0);
    v->speed = E_FX(6);
    e_ai_drive(e, v, d);
    E_CHECK(d->intent.move < 0);
    e_road_lane_point(&g_game_data, lane, E_FX(35), &ox, &oz, NULL);
    e_vehicle_get(e, other)->body.x = ox;
    e_vehicle_get(e, other)->body.z = oz;
    e_ai_drive(e, v, d);
    E_CHECK(d->intent.move >= 0);
    /* A car in the other lane (4 m to the left), 9 m ahead: no brake. */
    e_road_lane_point(&g_game_data, lane, E_FX(14), &ox, &oz, NULL);
    e_vehicle_get(e, other)->body.x = ox + 4 * info.dz;
    e_vehicle_get(e, other)->body.z = oz - 4 * info.dx;
    e_ai_drive(e, v, d);
    E_CHECK(d->intent.move >= 0);
    e_vehicle_remove(e, other);

    /* A pedestrian 5 m ahead: brake; stopped: no reverse. */
    e_road_lane_point(&g_game_data, lane, E_FX(10), &ox, &oz, NULL);
    ped = e_actor_spawn(e, G_ACTOR_PLAYER, ox, oz, 0, E_CTRL_SCRIPT, 0);
    E_REQUIRE(ped >= 0);
    e_ai_drive(e, v, d);
    E_CHECK(d->intent.move < 0);
    v->speed = 0;
    e_ai_drive(e, v, d);
    E_CHECK_EQ_INT(d->intent.move, 0);
    e_actor_remove(e, ped);
}

/* Driving with the real e_vehicle_step for 3 minutes (8 seeds): the car follows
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
        e_vehicle *v;
        int f, vi, off = 0, lanes = 0, last = -1, prev_mode = 0;
        E_REQUIRE(e != NULL);
        e_road_lane_point(&g_game_data, lane, E_FX(2), &x, &z, &h);
        vi = car(e, x, z, h, 0, 0);
        v = e_vehicle_get(e, vi);
        driver_for(e, vi);
        for (f = 0; f < 180 * FPS; f++) {
            drive_frame(e, vi, f);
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
            if (prev_mode == E_AI_DRIVE_UTURN && v->brain.mode == E_AI_DRIVE_LANE) uturns++;
            prev_mode = v->brain.mode;
            if (v->brain.lane != last) {
                last = v->brain.lane;
                lanes++;
            }
            if (v->brain.mode == E_AI_DRIVE_NODE &&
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
    e_vehicle *v;
    int f, vi, lead;
    double gap;
    E_REQUIRE(e != NULL);
    e_road_lane_point(&g_game_data, lane, E_FX(2), &x, &z, &h);
    e_road_lane_point(&g_game_data, lane, E_FX(35), &lx, &lz, NULL);
    vi = car(e, x, z, h, 0, 0);
    v = e_vehicle_get(e, vi);
    driver_for(e, vi);
    lead = car(e, lx, lz, h, 0, 0);
    for (f = 0; f < 15 * FPS; f++) {
        drive_frame(e, vi, f);
        drive_frame(e, lead, f);
    }
    lx = e_vehicle_get(e, lead)->body.x;
    lz = e_vehicle_get(e, lead)->body.z;
    gap = dist(v->body.x, v->body.z, lx, lz) - 2 * TO_D(G_VEH_HALF_L);
    printf("  stopped %.2f m behind (bumper to bumper), speed %.2f\n", gap, TO_D(v->speed));
    E_CHECK(gap > 0.5 && gap < 6.0);
    E_CHECK(v->speed < E_FX_FRAC(1, 4));
}

/* ------------------------------------------------------------------------- */
/* Scripted run                                                              */
/* ------------------------------------------------------------------------- */

/* 3 minutes of the whole game (spawner, round robin, real cars), the player
 * standing on a sidewalk corner and looking along a road: cars spawn with
 * AI drivers, never leave the road, none stays stuck for more than 30 s,
 * and the pools stay within their budgets. Writes ai_traffic_*.ppm. */
E_TEST(traffic_three_minutes)
{
    e_engine *e = start(4242, 1);
    e_fx sx[G_MAX_VEHICLES], sz[G_MAX_VEHICLES], x, z;
    int still[G_MAX_VEHICLES], was[G_MAX_VEHICLES];
    int f, i, off = 0, spawned = 0, max_cars = 0, worst_still = 0, max_chars = 0, shot = 0;
    E_REQUIRE(e != NULL);
    memset(still, 0, sizeof(still));
    memset(was, 0, sizeof(was));
    find_sidewalk(e, 125, 103, &x, &z);
    g_place(e, x, z, E_ANGLE_3QUARTER);     /* facing east, along the road */
    for (f = 0; f < 180 * FPS; f++) {
        int cars = 0;
        frame(e, 0);
        if (e_actor_count(e) > max_chars) max_chars = e_actor_count(e);
        E_REQUIRE(e_actor_count(e) <= G_MAX_CHARACTERS - G_AI_FREE_CHARS);
        for (i = 0; i < G_MAX_VEHICLES; i++) {
            const e_vehicle *v = e_vehicle_get(e, i);
            int ai = e_ai_driver_of(e, v) != NULL;
            if (!ai) {
                was[i] = 0;
                continue;
            }
            cars++;
            if (!was[i]) {
                spawned++;
                still[i] = 0;
                sx[i] = v->body.x;
                sz[i] = v->body.z;
            }
            was[i] = 1;
            if (cell_ground(e, v->body.x, v->body.z) != DATA_GROUND_ROAD) {
                if (off == 0) printf("  car %d off the road at %.1f %.1f, mode %d\n", i,
                                     TO_D(v->body.x), TO_D(v->body.z), v->brain.mode);
                off++;
            }
            if (f % FPS == 0) {
                if (dist(v->body.x, v->body.z, sx[i], sz[i]) < 1.0) {
                    if (++still[i] > worst_still) worst_still = still[i];
                } else {
                    still[i] = 0;
                }
                sx[i] = v->body.x;
                sz[i] = v->body.z;
            }
        }
        if (cars > max_cars) max_cars = cars;
        E_REQUIRE(cars <= G_AI_CARS);
        if (f > 30 * FPS && !shot) {
            /* The first frame after 30 s with an AI car in view, within 16 m. */
            e_view view;
            e_view_setup(&view, e_engine_camera(e));
            for (i = 0; i < G_MAX_VEHICLES; i++) {
                const e_vehicle *v = e_vehicle_get(e, i);
                if (e_ai_driver_of(e, v) != NULL && dist(v->body.x, v->body.z, x, z) < 16 &&
                    e_view_sphere_visible(&view, e_v3(v->body.x, v->body.y, v->body.z), E_FX(1))) {
                    write_ppm("ai_traffic_near.ppm");
                    shot = 1;
                    break;
                }
            }
        }
        if (f == 150 * FPS) write_ppm("ai_traffic_150s.ppm");
    }
    printf("  %d AI cars spawned, at most %d at once, %d frames off the road, longest "
           "standstill %d s, at most %d characters\n",
           spawned, max_cars, off, worst_still, max_chars);
    E_CHECK(spawned >= G_AI_CARS);
    E_CHECK(max_cars >= 3);
    E_CHECK_EQ_INT(off, 0);
    E_CHECK(worst_still <= 30);
}

/* The player takes a car from its AI driver: the driver is thrown out, its
 * brain starts again, it runs from the car and gets back to the sidewalk;
 * the AI stops driving the car, which now obeys the player. */
E_TEST(stealing_a_car_from_an_ai_driver)
{
    e_engine *e = start(8, 1);
    e_actor *p = g_player(), *d;
    e_vehicle *v;
    e_fx x, z;
    e_angle h;
    int vi, di, f, back = -1, fled = 0;
    uint16_t lane;
    E_REQUIRE(e != NULL);
    e_road_lane_point(&g_game_data, long_lane(), E_FX(6), &x, &z, &h);
    {
        /* The player 6 m to the right of the lane (on the sidewalk side),
         * so that the spawner keeps the car. */
        e_vec3 fw = e_yaw_forward(h);
        g_place(e, x - e_fxmul(fw.z, E_FX(6)), z + e_fxmul(fw.x, E_FX(6)), h);
        run(e, 0, 1);
    }
    vi = car(e, x, z, h, 0, 0);
    v = e_vehicle_get(e, vi);
    d = driver_for(e, vi);
    di = e_actor_index(e, d);
    run(e, 0, 2 * FPS);
    E_CHECK(v->brain.mode == E_AI_DRIVE_LANE || v->brain.mode == E_AI_DRIVE_NODE);
    E_CHECK(v->speed > E_FX(2));

    /* The player appears next to the car and presses "use". */
    {
        e_vec3 fw = e_yaw_forward(v->heading);
        g_place(e, v->body.x + e_fxmul(fw.z, E_FX(2)), v->body.z - e_fxmul(fw.x, E_FX(2)),
                v->heading);
    }
    frame(e, G_BTN_USE);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    E_CHECK_EQ_INT(p->vehicle, vi);
    E_CHECK_EQ_INT(v->driver, g_player_index());
    E_CHECK(!(d->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK_EQ_INT(d->ctrl, E_CTRL_AI);
    lane = v->brain.lane;
    for (f = 0; f < 8 * FPS; f++) {
        frame(e, 0);
        fled |= d->brain.mode == E_AI_WALK_FLEE;
        if (back < 0 && on_sidewalk(e, d)) back = f;
    }
    printf("  thrown-out driver: fled %d, on the sidewalk after %.2f s, mode %d\n", fled,
           (double)back / FPS, d->brain.mode);
    E_CHECK(d->flags & E_ACTOR_ACTIVE);
    E_CHECK_EQ_INT(e_actor_index(e, d), di);
    E_CHECK(fled);
    E_CHECK(back >= 0);
    E_CHECK(on_sidewalk(e, d));
    /* The car stopped under the player's zero input, the AI left it alone. */
    E_CHECK(e_fxabs(v->speed) < E_FX_FRAC(1, 2));
    E_CHECK_EQ_INT(v->brain.lane, lane);
    E_CHECK(v->flags & E_VEHICLE_ACTIVE);
}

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
            const e_actor *ch = e_actor_get(e, i);
            const e_cell *c;
            if (!e_ai_is_walker(ch)) {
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
 * lanes, the player): the host time of e_ai_update against a whole frame
 * (e_update + e_render). Also writes ai_*.ppm pictures of pedestrians. */
E_TEST(cost_with_full_pools)
{
    e_engine *e = start(77, 1);
    const e_actor *p;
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
        driver_for(e, car(e, x, z, h, E_FX(5), 0));
    }
    printf("  pool: %d characters, %d pedestrians placed\n", e_actor_count(e), n);
    E_CHECK(e_actor_count(e) >= 11);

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
    for (i = 0; i < reps; i++) e_ai_update(e, DT);
    t_ai = (now_s() - t0) / reps;
    printf("  host: frame %.1f us, e_ai_update %.2f us (%.2f%% of the frame); "
           "AI heap %u B\n",
           t_frame * 1e6, t_ai * 1e6, 100.0 * t_ai / t_frame,
           (unsigned)(sizeof(struct e_ai) + sizeof(e_traffic) + G_MAX_CHARACTERS +
                      G_MAX_VEHICLES));
    E_CHECK(t_ai < t_frame * 0.10);
}
