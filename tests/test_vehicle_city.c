/*
 * test_vehicle_city.c - cars in the real city (data.c, task T13): a scripted
 * drive of the player from the spawn point, and the host cost of stepping
 * G_MAX_VEHICLES cars. tests/test_vehicle.c covers the physics in detail on
 * the small map.
 *
 * The scripted drive puts one car next to the spawn point (only here: the
 * game itself spawns no car), gets in, drives east along the middle road and
 * turns south at the next crossing. Set E_TEST_PPM_DIR to a directory to save
 * a few frames of it as PPM images (drive_*.ppm):
 *     E_TEST_PPM_DIR=/tmp ./build/test_vehicle_city
 */
#include "e_test.h"
#include "e_engine.h"

/* The generated city data is not linked into the tests: build it here. */
#include "city/data.c"
#include "game_unity.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)
#define DT E_FX_FRAC(1, 30)
#define FPS 30

#define YAW_EAST E_ANGLE_3QUARTER

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];
static uint32_t g_prev_held;

static void present_band(void *user, int y, int h, const e_color *pixels)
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
    e_render(e, present_band, NULL);
}

static unsigned in_wall(e_engine *e, const g_vehicle *v)
{
    e_fx floor;
    return g_veh_probe(e_engine_world(e), v->body.x, v->body.z, v->heading, v->body.y, &floor);
}

/* 1 when the cell under (x, z) is a road cell. */
static int on_road(e_engine *e, e_fx x, e_fx z)
{
    return e_world_cell_at_pos(e_engine_world(e), x, z)->ground == DATA_GROUND_ROAD;
}

E_TEST(scripted_drive_in_the_city)
{
    /* Spawn (131, 108) facing east on the middle east-west road (z 104..112);
     * the next north-south road is at x 152..160. */
    static const struct { uint32_t held; int frames; const char *shot; } script[] = {
        { 0, 2, NULL },
        { G_BTN_USE, 1, "drive_enter.ppm" },
        { 0, 4, NULL },
        { E_BTN_UP, 66, "drive_east.ppm" },
        { E_BTN_DOWN, 12, NULL },
        { E_BTN_UP | E_BTN_RIGHT, 30, NULL },
        { E_BTN_UP, 30, "drive_turned.ppm" },
        { E_BTN_DOWN, 40, NULL },
        { G_BTN_USE, 1, NULL },
        { 0, 15, "drive_out.ppm" },
    };
    e_engine *e;
    g_character *p;
    g_vehicle *v;
    int iv, k, wall = 0, off_road = 0, frames = 0;
    double frame_us = 0;
    g_prev_held = 0;
    g_cutscene_set_intro(0);
    e = e_init(&g_game_data);
    E_REQUIRE(e != NULL);
    p = g_player();
    E_CHECK_EQ_INT(p->body.x, FX(131));
    E_CHECK_EQ_INT(p->body.z, FX(108));
    iv = g_vehicle_spawn(e, FX(131), FX(110), YAW_EAST, 0);
    E_REQUIRE(iv >= 0);
    v = g_vehicle_get(iv);

    for (k = 0; k < (int)E_ARRAY_COUNT(script); k++) {
        int i;
        for (i = 0; i < script[k].frames; i++) {
            clock_t t0 = clock();
            frame(e, script[k].held);
            frame_us += (double)(clock() - t0) * 1e6 / CLOCKS_PER_SEC;
            frames++;
            wall += in_wall(e, v) != 0;
            off_road += !on_road(e, v->body.x, v->body.z);
            if (getenv("E_TEST_VERBOSE") && frames % 5 == 0)
                printf("    %3d (%.1f, %.1f) %.0f deg %.1f m/s\n", frames, TO_D(v->body.x),
                       TO_D(v->body.z), v->heading * 360.0 / 65536.0, TO_D(v->speed));
        }
        if (script[k].shot != NULL) write_ppm(script[k].shot);
        if (k == 1) E_CHECK(p->flags & G_CHAR_IN_VEHICLE);
        if (k == 3) E_CHECK(v->body.x > FX(145));
    }
    printf("  drove to (%.1f, %.1f), heading %.0f deg, %d frames, %d off the road\n",
           TO_D(v->body.x), TO_D(v->body.z), v->heading * 360.0 / 65536.0, frames, off_road);
    printf("  host: %.0f us per whole frame (e_update + e_render) on average\n",
           frame_us / frames);
    E_CHECK_EQ_INT(wall, 0);
    E_CHECK(v->body.z > FX(116));             /* turned south */
    E_CHECK(!(p->flags & G_CHAR_IN_VEHICLE));
    E_CHECK_EQ_INT(v->driver, -1);
}

/* Host cost of g_vehicle_step for G_MAX_VEHICLES cars driving around the
 * spawn crossing (throttle and steering changing), against walls, kerbs and
 * each other. */
E_TEST(cost_of_stepping_eight_cars)
{
    enum { STEPS = 3000 };
    static const g_intent zero = { 0, 0, 0, { 0, 0, 0 } };
    e_engine *e;
    g_intent it[G_MAX_VEHICLES];
    uint32_t rng = 99u;
    clock_t t0;
    double us;
    int i, k, wall = 0, moving = 0;
    double dist = 0;
    g_cutscene_set_intro(0);
    e = e_init(&g_game_data);
    E_REQUIRE(e != NULL);
    for (k = 0; k < G_MAX_VEHICLES; k++) {
        E_REQUIRE(g_vehicle_spawn(e, FX(112 + 6 * k), FX(106 + 4 * (k % 2)), YAW_EAST, 0) == k);
        it[k] = zero;
    }
    t0 = clock();
    for (i = 0; i < STEPS; i++) {
        for (k = 0; k < G_MAX_VEHICLES; k++) {
            if ((i + 13 * k) % 45 == 0) {
                rng = rng * 1103515245u + 12345u;
                it[k].move = (e_fx)((rng >> 8) % 0x18000) - E_FX_FRAC(1, 4);
                it[k].turn = (e_fx)((rng >> 12) % 0x20000) - E_FX_ONE;
            }
            g_vehicle_step(e, g_vehicle_get(k), &it[k], DT);
        }
    }
    us = (double)(clock() - t0) * 1e6 / CLOCKS_PER_SEC / STEPS;
    /* Check that the benchmark did drive: a second, untimed run of the same
     * length measures the distance and the share of moving car steps. */
    for (i = 0; i < STEPS; i++) {
        for (k = 0; k < G_MAX_VEHICLES; k++) {
            g_vehicle *v = g_vehicle_get(k);
            if ((i + 13 * k) % 45 == 0) {
                rng = rng * 1103515245u + 12345u;
                it[k].move = (e_fx)((rng >> 8) % 0x18000) - E_FX_FRAC(1, 4);
                it[k].turn = (e_fx)((rng >> 12) % 0x20000) - E_FX_ONE;
            }
            g_vehicle_step(e, v, &it[k], DT);
            dist += fabs(TO_D(v->speed)) / FPS;
            moving += v->speed != 0;
        }
    }
    printf("  check run: %.0f m driven by %d cars in %d s, %.0f%% of the car steps moving\n",
           dist, G_MAX_VEHICLES, STEPS / FPS, 100.0 * moving / (STEPS * G_MAX_VEHICLES));
    E_CHECK(moving > STEPS * G_MAX_VEHICLES / 2);

    /* Worst case: every car at the top speed with dt = 0.1 s (the max: the
     * most sub-steps), east along the open middle road (road cells from
     * x = 76 m to the map edge at z 104..112), wrapped back to x = 90 m
     * before its end. */
    {
        const g_intent gas = { E_FX_ONE, 0, 0, { 0, 0, 0 } };
        clock_t t1;
        double us_fast, mean = 0;
        for (k = 0; k < G_MAX_VEHICLES; k++) {
            g_vehicle *v = g_vehicle_get(k);
            v->body.x = FX(80 + 20 * k);
            v->body.z = FX(k % 2 ? 110 : 106);
            v->body.y = 0;
            v->body.vy = 0;
            v->body.on_ground = 1;
            v->heading = YAW_EAST;
            v->steer = 0;
            v->speed = G_VEH_MAX_SPEED;
        }
        t1 = clock();
        for (i = 0; i < STEPS; i++) {
            for (k = 0; k < G_MAX_VEHICLES; k++) {
                g_vehicle *v = g_vehicle_get(k);
                g_vehicle_step(e, v, &gas, G_VEH_DT_MAX);
                if (v->body.x > FX(240)) v->body.x -= FX(150);
            }
        }
        us_fast = (double)(clock() - t1) * 1e6 / CLOCKS_PER_SEC / STEPS;
        for (k = 0; k < G_MAX_VEHICLES; k++) {
            mean += TO_D(g_vehicle_get(k)->speed);
            wall += in_wall(e, g_vehicle_get(k)) != 0;
        }
        mean /= G_MAX_VEHICLES;
        printf("  host, worst case (top speed, dt 0.1 s): %.2f us per frame for %d cars "
               "(%.2f us per car), mean speed %.1f m/s\n", us_fast, G_MAX_VEHICLES,
               us_fast / G_MAX_VEHICLES, mean);
        E_CHECK_NEAR(mean, 14.0, 0.01);
    }
    printf("  host: %.2f us per frame for %d cars (%.2f us per car), %.2f%% of a 24 fps frame\n",
           us, G_MAX_VEHICLES, us / G_MAX_VEHICLES, us / (1e6 / 24) * 100);
    printf("  RAM: g_vehicle %u B x %d = %u B (static pool), unchanged from T11\n",
           (unsigned)sizeof(g_vehicle), G_MAX_VEHICLES,
           (unsigned)(sizeof(g_vehicle) * G_MAX_VEHICLES));
    E_CHECK_EQ_INT(wall, 0);
    E_CHECK_EQ_INT((int)sizeof(g_vehicle), 56);
}
