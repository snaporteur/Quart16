/*
 * test_death_city.c - death and crushing in the real city (data.c): a
 * 2-minute scripted drive through pedestrians with the whole AI on,
 * the host cost of the crush checks, and pictures. tests/test_death.c covers
 * the rules in detail on the small map.
 *
 * Set E_TEST_PPM_DIR to a directory to save the pictures (death_*.ppm):
 *     E_TEST_PPM_DIR=/tmp ./build/test_death_city
 */
#include "e_test.h"
#include "e_engine.h"

#include "city/data.c"
#include "game_unity.h"
#include "e_vehicle_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)
#define FPS 24
#define DT E_FX_FRAC(1, FPS)

#define YAW_EAST E_ANGLE_3QUARTER

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];
static uint32_t g_prev_held;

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
    if (e != NULL) e_render(e, present_copy, NULL);
    return e;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* The sidewalk cell centre nearest to (x, z), in growing squares. */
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

/* Pool invariants (as tests/test_death.c). */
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
        if (((ch->flags & E_ACTOR_DEAD) != 0) != (ch->health == 0)) bad++;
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

/* A pedestrian standing on the road `ahead` metres in front of car v, or
 * -1 when the pool has no slot to spare. */
static int victim_ahead(e_engine *e, const e_vehicle *v, double ahead)
{
    e_vec3 f = e_yaw_forward(v->heading);
    int i;
    if (e_actor_count(e) >= G_MAX_CHARACTERS - G_AI_FREE_CHARS) return -1;
    i = e_actor_spawn(e, G_ACTOR_PLAYER, v->body.x + e_fxmul(f.x, FX(ahead)),
                          v->body.z + e_fxmul(f.z, FX(ahead)), (e_angle)(v->heading + 0x2000),
                          E_CTRL_AI, 0);
    if (i >= 0) e_actor_get(e, i)->prefab = DATA_PREFAB_PEDESTRIAN;
    return i;
}

/* ------------------------------------------------------------------------- */

/* Two minutes at the wheel through the city with the AI on: a pedestrian is
 * put on the road ahead of the car every few seconds, the player dies once
 * on the way and respawns. Nothing crashes, nothing gets stuck, the pools
 * stay consistent and corpses come and go. */
E_TEST(two_minutes_running_people_over)
{
    e_engine *e = start(4242, 1);
    e_actor *p;
    e_vehicle *v;
    int vi, f, kills = 0, hurt = 0, bad = 0, worst_corpse = 0, corpses_seen = 0;
    int unstick = 0, car_stuck = 0, worst_car_stuck = 0, respawned = 0;
    int ai_stuck[G_MAX_VEHICLES];
    uint8_t was_dead[G_MAX_CHARACTERS];
    e_fx lx = 0, lz = 0;
    E_REQUIRE(e != NULL);
    memset(ai_stuck, 0, sizeof(ai_stuck));
    memset(was_dead, 0, sizeof(was_dead));
    p = g_player();
    vi = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(131), FX(110), YAW_EAST, 0);
    E_REQUIRE(vi >= 0);
    v = e_vehicle_get(e, vi);
    run(e, G_BTN_USE, 1);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);

    for (f = 0; f < 120 * FPS; f++) {
        uint32_t held = E_BTN_UP;
        int i;
        if (unstick > 0) {
            held = E_BTN_DOWN | E_BTN_LEFT;   /* back out of a wall */
            unstick--;
        } else if ((f / (6 * FPS)) % 3 == 2 && (f % (6 * FPS)) < FPS * 3 / 4) {
            held |= E_BTN_RIGHT;
        }
        if (!(p->flags & E_ACTOR_IN_VEHICLE)) held = 0;
        if (f == 70 * FPS && (p->flags & E_ACTOR_IN_VEHICLE)) {
            e_actor_kill(e, g_player_index(), -1);   /* shot at the wheel */
        }
        if (f % (3 * FPS) == FPS && (p->flags & E_ACTOR_IN_VEHICLE)) {
            victim_ahead(e, v, 9 + 0.5 * TO_D(v->speed));
        }
        frame(e, held);

        /* The player respawns on foot; walk back to its car and get in. */
        if (f > 70 * FPS && !respawned && e_actor_alive(p)) {
            respawned = f;
            g_place(e, v->body.x - FX(2.6), v->body.z, v->heading);
            run(e, G_BTN_USE, 1);
        }
        if ((p->flags & E_ACTOR_IN_VEHICLE) && unstick == 0 && f % FPS == 0) {
            double dx = TO_D(v->body.x - lx), dz = TO_D(v->body.z - lz);
            if (dx * dx + dz * dz < 1.0) {
                unstick = FPS;
                car_stuck++;
            }
            lx = v->body.x;
            lz = v->body.z;
        }
        for (i = 0; i < G_MAX_CHARACTERS; i++) {
            const e_actor *ch = e_actor_get(e, i);
            int dead = (ch->flags & (E_ACTOR_ACTIVE | E_ACTOR_DEAD)) ==
                       (E_ACTOR_ACTIVE | E_ACTOR_DEAD);
            if (dead && !was_dead[i]) {
                corpses_seen++;
                if (ch->last_attacker == g_player_index()) kills++;
            }
            if (!dead && (ch->flags & E_ACTOR_ACTIVE) && ch->health < G_CHAR_MAX_HEALTH) hurt++;
            if (dead && i != g_player_index() && ch->dead_time > worst_corpse) {
                worst_corpse = ch->dead_time;
            }
            was_dead[i] = (uint8_t)dead;
        }
        /* AI cars: a stop behind a corpse lasts until the corpse goes. */
        for (i = 0; i < G_MAX_VEHICLES; i++) {
            const e_vehicle *o = e_vehicle_get(e, i);
            if (e_ai_driver_of(e, o) != NULL && e_fxabs(o->speed) < E_FX_HALF) {
                if (++ai_stuck[i] > worst_car_stuck) worst_car_stuck = ai_stuck[i];
            } else {
                ai_stuck[i] = 0;
            }
        }
        bad += pool_errors(e);
        E_REQUIRE(e_actor_count(e) <= G_MAX_CHARACTERS);
        E_REQUIRE(e_vehicle_count(e) <= G_MAX_VEHICLES);
        if (f == 70 * FPS + 4) write_ppm("death_city_player_dead.ppm");
    }
    printf("  %d deaths (%d by the player), %d hurt-frames, oldest corpse %.1f s, "
           "player car unstuck %d times, longest AI car stop %.1f s, respawn at %.1f s\n",
           corpses_seen, kills, hurt, worst_corpse / 64.0, car_stuck,
           worst_car_stuck / (double)FPS, respawned / (double)FPS);
    E_CHECK_EQ_INT(bad, 0);
    E_CHECK(kills >= 3);
    E_CHECK(worst_corpse <= (int)E_ACTOR_DEAD_TICKS(G_AI_CORPSE_TIME) + 16);
    E_CHECK(respawned > 70 * FPS && respawned <= 70 * FPS + 4 * FPS);
    E_CHECK(e_actor_alive(p));
    E_CHECK(worst_car_stuck < 40 * FPS);
}

/* Host cost of the crush test: e_veh__crush on a character that the front
 * reaches (the whole computation, under the damage threshold so that
 * nothing changes), and e_veh__push_actors with the full pool around
 * but nobody touching the car (the usual case). */
E_TEST(cost_of_the_crush_checks)
{
    e_engine *e = start(5, 0);
    e_vehicle *v;
    e_veh_pose before;
    int vi, i, n = 0, reps = 2000000, hits = 0;
    double t0, t_crush, t_push, t_step;
    E_REQUIRE(e != NULL);
    vi = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(131), FX(110), YAW_EAST, 0);
    E_REQUIRE(vi >= 0);
    v = e_vehicle_get(e, vi);
    v->speed = FX(2.9);
    before.x = v->body.x - FX(1);
    before.z = v->body.z;
    before.heading = v->heading;
    while (e_actor_count(e) < G_MAX_CHARACTERS) {
        if (e_actor_spawn(e, G_ACTOR_PLAYER, v->body.x + FX(2.2), v->body.z + FX(0.1 * n), 0,
                              E_CTRL_SCRIPT, 0) < 0) break;
        n++;
    }
    t0 = now_s();
    for (i = 0; i < reps; i++) hits += e_veh__crush(e, v, &before, 1, e_actor_get(e, 1));
    t_crush = (now_s() - t0) / reps;
    E_CHECK_EQ_INT(hits, 0);
    E_CHECK_EQ_INT(e_actor_get(e, 1)->health, G_CHAR_MAX_HEALTH);

    /* Everyone 10 m away. */
    for (i = 1; i < G_MAX_CHARACTERS; i++) {
        e_actor_get(e, i)->body.z = v->body.z + FX(10);
    }
    reps = 200000;
    t0 = now_s();
    for (i = 0; i < reps; i++) e_veh__push_actors(e, v, &before);
    t_push = (now_s() - t0) / reps;
    reps = 20000;
    t0 = now_s();
    {
        e_intent gas;
        memset(&gas, 0, sizeof(gas));
        for (i = 0; i < reps; i++) {
            v->body.x = FX(131);
            v->speed = FX(8);
            e_vehicle_step(e, v, &gas, DT);
        }
    }
    t_step = (now_s() - t0) / reps;
    printf("  host: e_veh__crush %.1f ns per character hit; e_veh__push_actors "
           "(12 characters, none touching) %.1f ns; whole e_vehicle_step %.2f us\n",
           t_crush * 1e9, t_push * 1e9, t_step * 1e6);
}

/* Pictures: a corpse lying on the sidewalk, and a car that has just run
 * someone over (death_*.ppm, E_TEST_PPM_DIR). */
E_TEST(pictures)
{
    e_engine *e = start(9, 0);
    e_actor *p, *ped;
    e_vehicle *v;
    e_camera *cam;
    e_fx x, z;
    int ip, vi, f;
    E_REQUIRE(e != NULL);
    p = g_player();

    /* 1. A pedestrian killed on the sidewalk north of the road, seen from
     * the follow camera of the player standing on the road. */
    find_sidewalk(e, TO_D(p->body.x) + 4, TO_D(p->body.z) - 5, &x, &z);
    ip = e_actor_spawn(e, G_ACTOR_PLAYER, x, z, E_ANGLE_QUARTER, E_CTRL_AI, 0);
    E_REQUIRE(ip >= 0);
    ped = e_actor_get(e, ip);
    ped->prefab = DATA_PREFAB_PEDESTRIAN;
    e_actor_kill(e, ip, g_player_index());
    g_get_state()->debug = 1;
    cam = e_engine_camera(e);
    cam->pos = e_v3(x - FX(1), ped->body.y + FX(3), z + FX(5));
    e_camera_look_at(cam, e_v3(x, ped->body.y, z));
    frame(e, 0);
    write_ppm("death_corpse_sidewalk.ppm");
    g_get_state()->debug = 0;
    e_actor_remove(e, ip);

    /* 2. The player drives east at ~12 m/s into a pedestrian on the road;
     * the frames right after the hit and half a second later, the body behind. */
    vi = e_vehicle_spawn(e, G_VEHICLE_CAR, FX(131), FX(110), YAW_EAST, 0);
    E_REQUIRE(vi >= 0);
    v = e_vehicle_get(e, vi);
    g_get_state()->cam.snap = 1;
    run(e, G_BTN_USE, 1);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    run(e, E_BTN_UP, 2 * FPS);
    ip = victim_ahead(e, v, 16);
    E_REQUIRE(ip >= 0);
    ped = e_actor_get(e, ip);
    ped->ctrl = E_CTRL_SCRIPT;   /* stands there, does not flee */
    for (f = 0; f < 3 * FPS && e_actor_alive(ped); f++) frame(e, E_BTN_UP);
    printf("  run over at %.1f m/s after %d frames: %s\n", TO_D(v->speed), f,
           e_actor_alive(ped) ? "alive" : "dead");
    E_CHECK(!e_actor_alive(ped));
    run(e, 0, 2);
    write_ppm("death_runover_hit.ppm");
    run(e, E_BTN_UP, FPS / 2);   /* drives on, over the body */
    /* Seen from the kerb (debug camera; the player's car is frozen). */
    g_get_state()->debug = 1;
    cam->pos = e_v3(ped->body.x - FX(3), ped->body.y + FX(3.5), ped->body.z - FX(6));
    e_camera_look_at(cam, e_v3((ped->body.x + v->body.x) / 2, ped->body.y,
                               (ped->body.z + v->body.z) / 2));
    frame(e, 0);
    write_ppm("death_runover_after.ppm");
    g_get_state()->debug = 0;
}
