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
    /* Walkable: the pavement, and the crossings. */
    return (e_world_cell_at_pos(world(e), ch->body.x, ch->body.z)->flags & E_CELL_WALK) != 0;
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

/* Stands on the road until something threatens it. */
static void ai_order_stay_on_the_road(e_engine *e, int i)
{
    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_STAY, 0, 0, -1, 0));
}

/* An actor on foot near the middle of a long pavement beside a road, its cell in
 * *cx, *cz: (120, 100) is on the pavement north of the middle road. */
static e_actor *a_walker(e_engine *e, double x, double z)
{
    e_fx fx, fz;
    int i;
    find_sidewalk(e, x, z, &fx, &fz);
    i = spawn_walker(e, fx, fz, 0);
    E_REQUIRE(i >= 0);
    return e_actor_get(e, i);
}

static int scared(const e_actor *ch)
{
    return ch->brain.mode == E_AI_WALK_FLEE || ch->brain.mode == E_AI_WALK_DODGE;
}

/* Puts car vi with the player at the wheel. */
static void player_drives(e_engine *e, int vi)
{
    const e_vehicle *v = e_vehicle_get(e, vi);
    g_place(e, v->body.x, v->body.z, v->heading);
    E_REQUIRE(e_vehicle_try_enter(e, g_player_index()) == vi);
}

/* What is not a threat: a parked car, the player on foot, the player's car on the
 * road. What is: the player's car on the pavement. */
E_TEST(pedestrian_fears_only_threats)
{
    e_engine *e = start(42, 1);
    e_actor *ch;
    int i, vi, ran = 0;
    double d0, d1;
    E_REQUIRE(e != NULL);
    ch = a_walker(e, 120, 100);
    run(e, 0, FPS);
    vi = car(e, ch->body.x + FX(3), ch->body.z, 0, 0, E_VEHICLE_PERSISTENT);
    for (i = 0; i < 2 * FPS; i++) {
        frame(e, 0);
        E_CHECK(!scared(ch));
    }
    g_place(e, ch->body.x + FX(1.5), ch->body.z, 0);
    for (i = 0; i < 2 * FPS; i++) {
        frame(e, 0);
        E_CHECK(!scared(ch));
    }
    e_vehicle_remove(e, vi);

    /* On the road (z = 104..112), beside the pavement, at full speed. */
    vi = car(e, ch->body.x - FX(14), FX(106), E_ANGLE_3QUARTER, FX(12), E_VEHICLE_PERSISTENT);
    player_drives(e, vi);
    for (i = 0; i < 2 * FPS; i++) {
        frame(e, E_BTN_UP);
        E_CHECK(!scared(ch));
    }
    e_vehicle_exit(e, vi);
    e_vehicle_remove(e, vi);

    /* On the pavement, 6 m away, not straight at it. */
    find_sidewalk(e, 120, 100, &ch->body.x, &ch->body.z);
    vi = car(e, ch->body.x + FX(6), ch->body.z, E_ANGLE_3QUARTER, FX(3), E_VEHICLE_PERSISTENT);
    player_drives(e, vi);
    d0 = dist(ch->body.x, ch->body.z, e_vehicle_get(e, vi)->body.x, e_vehicle_get(e, vi)->body.z);
    for (i = 0; i < FPS; i++) {
        frame(e, 0);
        ran |= ch->brain.mode == E_AI_WALK_FLEE && (ch->intent.buttons & E_INTENT_RUN) != 0;
    }
    d1 = dist(ch->body.x, ch->body.z, e_vehicle_get(e, vi)->body.x, e_vehicle_get(e, vi)->body.z);
    printf("  car on the pavement: %.2f m -> %.2f m after 1 s\n", d0, d1);
    E_CHECK(ran);
    E_CHECK(d1 > d0);
    E_CHECK(on_sidewalk(e, ch));
    e_vehicle_exit(e, vi);
    e_vehicle_remove(e, vi);
    run(e, 0, 5 * FPS);
    E_CHECK(!scared(ch));
}

/* A car about to run it over: most step aside, some stand there. */
E_TEST(pedestrians_step_aside_from_a_car)
{
    int seed, saved = 0, hit = 0;
    for (seed = 1; seed <= 24; seed++) {
        e_engine *e = start((uint32_t)seed * 977u, 1);
        e_actor *ch;
        int i, vi, c;
        E_REQUIRE(e != NULL);
        vi = car(e, FX(131), FX(106), E_ANGLE_3QUARTER, FX(10), E_VEHICLE_PERSISTENT);
        player_drives(e, vi);
        c = spawn_walker(e, FX(146), FX(106), 0);
        E_REQUIRE(c >= 0);
        ch = e_actor_get(e, c);
        ai_order_stay_on_the_road(e, c);
        for (i = 0; i < 2 * FPS && e_actor_alive(ch); i++) frame(e, E_BTN_UP);
        if (e_actor_alive(ch) && ch->health == e_actor_type_of(e, ch)->max_health) saved++;
        else hit++;
    }
    printf("  %d stepped aside, %d were hit\n", saved, hit);
    E_CHECK(saved >= 12);
    E_CHECK(hit >= 2);
}

/* Three minutes of traffic with nobody driving but the AI: no pedestrian of the
 * pavement is ever scared, and the traffic hurts nobody. */
E_TEST(normal_traffic_scares_and_hurts_nobody)
{
    e_engine *e = start(77, 1);
    int f, i, frames = 0, scares = 0, hurt = 0, crossed = 0, was[G_MAX_CHARACTERS];
    e_fx x, z;
    E_REQUIRE(e != NULL);
    memset(was, 0, sizeof(was));
    find_sidewalk(e, 125, 103, &x, &z);
    g_place(e, x, z, E_ANGLE_3QUARTER);
    for (f = 0; f < 180 * FPS; f++) {
        frame(e, 0);
        for (i = 0; i < G_MAX_CHARACTERS; i++) {
            const e_actor *ch = e_actor_get(e, i);
            const e_cell *c = e_world_cell_at_pos(world(e), ch->body.x, ch->body.z);
            if (!e_ai_is_walker(ch)) continue;
            frames++;
            if (c->flags & E_CELL_CROSSING) crossed++;
            /* One that stepped back from a crossing is scared for a while. */
            else if (scared(ch) && !was[i]) scares++;
            was[i] = scared(ch) || (c->flags & E_CELL_CROSSING) != 0;
            if (ch->health < e_actor_type_of(e, ch)->max_health) hurt++;
        }
    }
    printf("  %d pedestrian-frames, %d on crossings, %d scared off them, %d hurt\n", frames,
           crossed, scares, hurt);
    E_CHECK_EQ_INT(hurt, 0);
    E_CHECK_EQ_INT(scares, 0);
    E_CHECK(crossed > 100);
}

/* ------------------------------------------------------------------------- */
/* Orders                                                                    */
/* ------------------------------------------------------------------------- */

/* Runs until the order is over; the seconds it took, or -1. */
static double obey(e_engine *e, int i, int seconds)
{
    int f;
    for (f = 0; f < seconds * FPS; f++) {
        frame(e, 0);
        if (e_ai_order_state(e, i) != E_AI_ORDER_BUSY) return (double)f / FPS;
    }
    return -1;
}

/* Going round the block and across a road, by the pavements and the crossings. */
E_TEST(goto_finds_its_way_by_the_pavements)
{
    e_engine *e = start(11, 1);
    e_actor *ch;
    e_fx x, z;
    int i, f, off = 0;
    E_REQUIRE(e != NULL);
    ch = a_walker(e, 110, 102);
    i = e_actor_index(e, ch);
    ch->flags |= E_ACTOR_PERSISTENT;
    find_sidewalk(e, 130, 114, &x, &z);     /* the other side of the road */
    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_GOTO, x, z, -1, 0));
    for (f = 0; f < 120 * FPS && e_ai_order_state(e, i) == E_AI_ORDER_BUSY; f++) {
        frame(e, 0);
        off += !on_sidewalk(e, ch);
    }
    printf("  across the road in %.1f s, %d frames off the pavements; %.2f m from the point\n",
           (double)f / FPS, off, dist(ch->body.x, ch->body.z, x, z));
    E_CHECK_EQ_INT(e_ai_order_state(e, i), E_AI_ORDER_DONE);
    E_CHECK(dist(ch->body.x, ch->body.z, x, z) < 0.7);
    E_CHECK_EQ_INT(off, 0);
    /* It stays there. */
    run(e, 0, 5 * FPS);
    E_CHECK(dist(ch->body.x, ch->body.z, x, z) < 1);

    /* Straight across when it may walk anywhere. */
    find_sidewalk(e, 130, 102, &x, &z);
    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_GOTO, x, z, -1,
                         E_AI_ORDER_ANYWHERE | E_AI_ORDER_RUN));
    E_CHECK(obey(e, i, 20) > 0);
    E_CHECK_EQ_INT(e_ai_order_state(e, i), E_AI_ORDER_DONE);

    /* Nowhere to go: inside a building. */
    E_CHECK(!e_ai_order(e, g_player_index(), E_AI_ORDER_STAY, 0, 0, -1, 0));
    E_CHECK(!e_ai_order(e, i, 99, 0, 0, -1, 0));
    /* Back to a stroll. */
    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_WANDER, 0, 0, -1, 0));
    x = ch->body.x;
    z = ch->body.z;
    run(e, 0, 8 * FPS);
    E_CHECK(dist(ch->body.x, ch->body.z, x, z) > 2);
    E_CHECK(on_sidewalk(e, ch));
}

E_TEST(stay_follow_and_flee)
{
    e_engine *e = start(12, 1);
    e_actor *ch;
    const e_actor *p;
    e_fx x, z;
    int i, f, worst = 0;
    E_REQUIRE(e != NULL);
    p = g_player();
    ch = a_walker(e, 125, 102);
    i = e_actor_index(e, ch);
    ch->flags |= E_ACTOR_PERSISTENT;
    x = ch->body.x;
    z = ch->body.z;
    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_STAY, 0, 0, -1, E_AI_ORDER_CALM));
    run(e, 0, 3 * FPS);
    e_ai_alert(e, x + FX(1), z, FX(10));
    run(e, 0, 3 * FPS);
    E_CHECK(dist(ch->body.x, ch->body.z, x, z) < 0.2);

    /* Not calm: the alert first, then back to the order. */
    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_STAY, 0, 0, -1, 0));
    e_ai_alert(e, x + FX(1), z, FX(10));
    run(e, 0, 3 * FPS);
    E_CHECK(dist(ch->body.x, ch->body.z, x, z) > 3);

    /* The player walks away: it follows. */
    g_place(e, FX(131), FX(108), E_ANGLE_3QUARTER);
    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_FOLLOW, 0, 0, g_player_index(),
                         E_AI_ORDER_RUN | E_AI_ORDER_ANYWHERE));
    run(e, 0, 8 * FPS);
    for (f = 0; f < 6 * FPS; f++) {
        frame(e, E_BTN_UP);
        if ((int)dist(ch->body.x, ch->body.z, p->body.x, p->body.z) > worst)
            worst = (int)dist(ch->body.x, ch->body.z, p->body.x, p->body.z);
    }
    run(e, 0, 4 * FPS);
    printf("  followed at %d m at most, then %.1f m\n", worst,
           dist(ch->body.x, ch->body.z, p->body.x, p->body.z));
    E_CHECK(worst < 14);
    E_CHECK(dist(ch->body.x, ch->body.z, p->body.x, p->body.z) < 4);

    E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_FLEE, ch->body.x, ch->body.z, -1, 0));
    x = ch->body.x;
    z = ch->body.z;
    E_CHECK(obey(e, i, 30) > 0);
    E_CHECK(dist(ch->body.x, ch->body.z, x, z) > 18);
    /* The slot of a removed actor forgets its order. */
    e_actor_remove(e, i);
    f = spawn_walker(e, x, z, 0);
    E_CHECK_EQ_INT(f, i);
    E_CHECK_EQ_INT(e_ai_order_kind(e, f), E_AI_ORDER_WANDER);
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
    /* Room is kept for the drivers, the player and the persistent one. */
    E_CHECK(max_walkers >= G_MAX_CHARACTERS - G_AI_FREE_CHARS - G_AI_CARS - 2);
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

/* A parked car in the lane: the driver stops behind it, then drives round it by
 * the left, without touching it, and goes on in its lane. */
E_TEST(driver_goes_round_a_parked_car)
{
    e_engine *e = start(3, 0);
    int lane = long_lane();
    e_road_lane_info l;
    e_fx x, z, lx, lz;
    e_angle h;
    e_vehicle *v;
    int f, vi, lead, stopped = -1, passed = -1;
    double nearest = 1e9, off = 0;
    E_REQUIRE(e != NULL);
    e_road_lane_info_get(&g_game_data, lane, &l);
    e_road_lane_point(&g_game_data, lane, E_FX(2), &x, &z, &h);
    e_road_lane_point(&g_game_data, lane, E_FX(25), &lx, &lz, NULL);
    vi = car(e, x, z, h, 0, 0);
    v = e_vehicle_get(e, vi);
    driver_for(e, vi);
    lead = car(e, lx, lz, h, 0, 0);
    for (f = 0; f < 25 * FPS; f++) {
        double d = dist(v->body.x, v->body.z, lx, lz);
        drive_frame(e, vi, f);
        drive_frame(e, lead, f);
        if (stopped < 0 && f > FPS && v->speed < E_FX_FRAC(1, 4)) stopped = f;
        if (stopped >= 0 && passed < 0 && d < nearest) nearest = d;
        if (passed < 0 && (v->brain.lane != lane || v->brain.along > E_FX(25 + 6))) {
            passed = f;
        }
        if (passed >= 0 && v->brain.lane == lane && v->brain.along > E_FX(25 + 18)) {
            off = fabs(TO_D(e_fxmul(v->body.x - l.x0, l.dz) - e_fxmul(v->body.z - l.z0, l.dx)));
        }
        E_CHECK_EQ_INT(cell_ground(e, v->body.x, v->body.z), DATA_GROUND_ROAD);
    }
    printf("  stopped after %.1f s, passed after %.1f s, centres %.2f m apart at least, then "
           "%.2f m off its lane\n", (double)stopped / FPS, (double)passed / FPS, nearest, off);
    E_CHECK(stopped > 0);
    E_CHECK(passed > stopped);
    E_CHECK(nearest > 2 * TO_D(G_VEH_HALF_W) + 0.5);
    E_CHECK(off < 1.0);
    /* The parked car was not pushed. */
    E_CHECK(dist(e_vehicle_get(e, lead)->body.x, e_vehicle_get(e, lead)->body.z, lx, lz) < 0.1);
}

/* Ten minutes of eight drivers in the streets around one junction: nobody leaves
 * the road, and nobody stands still for long. */
E_TEST(eight_drivers_ten_minutes)
{
    int f, i, off = 0, worst = 0, still[G_MAX_VEHICLES], lanes = 0, last[G_MAX_VEHICLES];
    int touch = 0, j;
    e_fx px[G_MAX_VEHICLES], pz[G_MAX_VEHICLES];
    e_engine *e = start(5, 0);
    E_REQUIRE(e != NULL);
    memset(still, 0, sizeof(still));
    {
        /* The player off the road: they would wait for it. */
        e_fx x, z;
        find_sidewalk(e, 125, 103, &x, &z);
        g_place(e, x, z, 0);
    }
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        e_fx x, z;
        e_angle h;
        e_road_lane_point(&g_game_data, 40 + 3 * i, E_FX(6), &x, &z, &h);
        E_REQUIRE(car(e, x, z, h, 0, 0) == i);
        driver_for(e, i);
        last[i] = -1;
        px[i] = pz[i] = 0;
    }
    for (f = 0; f < 600 * FPS; f++) {
        for (i = 0; i < G_MAX_VEHICLES; i++) {
            const e_vehicle *v = e_vehicle_get(e, i);
            drive_frame(e, i, f + i);
            off += cell_ground(e, v->body.x, v->body.z) != DATA_GROUND_ROAD;
            if (v->brain.lane != last[i]) lanes++;
            last[i] = v->brain.lane;
            for (j = 0; j < i; j++) {
                const e_vehicle *o = e_vehicle_get(e, j);
                touch += dist(v->body.x, v->body.z, o->body.x, o->body.z) < 1.8;
            }
            if (f % FPS == 0) {
                still[i] = dist(v->body.x, v->body.z, px[i], pz[i]) < 0.5 ? still[i] + 1 : 0;
                if (still[i] > worst) worst = still[i];
                px[i] = v->body.x;
                pz[i] = v->body.z;
            }
        }
    }
    printf("  %d lanes driven, %d frames off the road, %d too close, longest standstill %d s\n",
           lanes, off, touch, worst);
    E_CHECK_EQ_INT(off, 0);
    E_CHECK(lanes > 600);
    E_CHECK(worst <= 25);
}

/* Drivers sent to the other end of the city get there, by the routes. */
E_TEST(drivers_go_where_they_are_told)
{
    static const double places[][2] = { { 210, 200 }, { 30, 220 }, { 220, 40 }, { 60, 60 } };
    unsigned k;
    for (k = 0; k < E_ARRAY_COUNT(places); k++) {
        e_engine *e = start(9 + k, 0);
        e_fx x, z;
        e_angle h;
        e_vehicle *v;
        int vi, f, i;
        E_REQUIRE(e != NULL);
        e_road_lane_point(&g_game_data, long_lane(), E_FX(6), &x, &z, &h);
        vi = car(e, x, z, h, 0, 0);
        v = e_vehicle_get(e, vi);
        i = e_actor_index(e, driver_for(e, vi));
        E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_GOTO, FX(places[k][0]), FX(places[k][1]), -1, 0));
        for (f = 0; f < 240 * FPS && e_ai_order_state(e, i) == E_AI_ORDER_BUSY; f++) {
            drive_frame(e, vi, f);
        }
        printf("  (%.0f, %.0f): %.0f s, %.1f m from it\n", places[k][0], places[k][1],
               (double)f / FPS, dist(v->body.x, v->body.z, FX(places[k][0]), FX(places[k][1])));
        E_CHECK_EQ_INT(e_ai_order_state(e, i), E_AI_ORDER_DONE);
        for (f = 0; f < 4 * FPS; f++) drive_frame(e, vi, f);
        E_CHECK(v->speed < E_FX_FRAC(1, 4));
        /* Then told to wander: off again. */
        E_REQUIRE(e_ai_order(e, i, E_AI_ORDER_WANDER, 0, 0, -1, 0));
        x = v->body.x;
        z = v->body.z;
        for (f = 0; f < 4 * FPS; f++) drive_frame(e, vi, f);
        E_CHECK(dist(v->body.x, v->body.z, x, z) > 4);
    }
}

/* A shot near a driver: it speeds up for a while. */
E_TEST(drivers_get_away_from_a_danger)
{
    e_engine *e = start(8, 0);
    e_fx x, z, top = 0;
    e_angle h;
    e_vehicle *v;
    int vi, f;
    E_REQUIRE(e != NULL);
    e_road_lane_point(&g_game_data, long_lane(), E_FX(2), &x, &z, &h);
    vi = car(e, x, z, h, G_AI_CAR_CRUISE, 0);
    v = e_vehicle_get(e, vi);
    driver_for(e, vi);
    e_ai_alert(e, x + FX(3), z, FX(15));
    for (f = 0; f < 4 * FPS; f++) {
        drive_frame(e, vi, f);
        top = e_fxmax(top, v->speed);
    }
    E_CHECK(top > G_AI_CAR_CRUISE + E_FX(1));
    for (; f < 30 * FPS; f++) drive_frame(e, vi, f);
    E_CHECK(!(v->brain.flags & E_AI_DRIVE_PANIC));
    E_CHECK(v->speed <= G_AI_CAR_CRUISE + E_FX_HALF);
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

/* A driver told to attack the player, who stands on the pavement far along the road,
 * drives there, stops, gets out and shoots. */
E_TEST(a_driver_that_attacks_gets_out)
{
    e_engine *e = start(31, 1);
    const e_actor *p = g_player();
    e_fx x, z, px, pz, along = 0;
    e_angle h;
    e_vec3 fw;
    int vi, di, f, out = -1, lane;
    E_REQUIRE(e != NULL);
    lane = e_road_nearest_lane(&g_game_data, E_FX(120), 0, E_FX(100), E_ANGLE_QUARTER, E_FX(40),
                               &along);
    E_REQUIRE(lane >= 0);
    e_road_lane_point(&g_game_data, lane, E_FX(2), &x, &z, &h);
    fw = e_yaw_forward(h);
    find_sidewalk(e, TO_D(x + e_fxmul(fw.x, E_FX(22)) - e_fxmul(fw.z, E_FX(5))),
                  TO_D(z + e_fxmul(fw.z, E_FX(22)) + e_fxmul(fw.x, E_FX(5))), &px, &pz);
    g_place(e, px, pz, h);
    vi = car(e, x, z, h, 0, E_VEHICLE_PERSISTENT);
    di = e_actor_index(e, driver_for(e, vi));
    e_actor_get(e, di)->flags |= E_ACTOR_PERSISTENT;
    g_weapon_give(di, G_WPN_PISTOL, 60);
    E_REQUIRE(e_ai_order(e, di, E_AI_ORDER_ATTACK, 0, 0, g_player_index(), 0));
    for (f = 0; f < 40 * FPS && p->health == G_CHAR_MAX_HEALTH; f++) {
        frame(e, 0);
        if (out < 0 && !(e_actor_get(e, di)->flags & E_ACTOR_IN_VEHICLE)) {
            out = f;
            E_CHECK(e_fxabs(e_vehicle_get(e, vi)->speed) < E_FX(1));
        }
    }
    printf("  out of the car after %.1f s, first hit after %.1f s\n", (double)out / FPS,
           (double)f / FPS);
    E_CHECK(out >= 0);
    E_CHECK(p->health < G_CHAR_MAX_HEALTH);
    E_CHECK_EQ_INT(p->last_attacker, di);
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
        int lane = e_road_nearest_lane(&g_game_data, p->body.x + FX(10 * i), 0, p->body.z,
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
           (unsigned)(sizeof(struct e_ai) + sizeof(e_traffic) +
                      G_MAX_CHARACTERS * (1 + sizeof(e_ai_walker)) +
                      G_MAX_VEHICLES));
    E_CHECK(t_ai < t_frame * 0.10);
}
