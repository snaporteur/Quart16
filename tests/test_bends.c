/*
 * test_bends.c - the traffic on roads of any angle, with bends, a sharp dead end
 * and a one-way road of two lanes (bends/data.c, drawn by
 * workflow/test_assets_gen/src/maps/bends.rs).
 */
#include "e_test.h"
#include "e_engine.h"

#include "bends/data.c"
#include "game_unity.h"
#include "e_roads.h"
#include "e_ai_internal.h"

#include <math.h>
#include <stdio.h>

#define TO_D(x) ((double)(x) / 65536.0)
#define FPS 24
#define DT E_FX_FRAC(1, FPS)

static const e_game_data *D = &g_game_data;

static void present(void *user, int y, int h, const e_color *pixels)
{
    (void)user; (void)y; (void)h; (void)pixels;
}

static e_engine *start(uint32_t seed)
{
    e_engine *e = e_init(&g_game_data);
    E_REQUIRE(e != NULL);
    e_ai_seed(e, seed);
    e_ai_set_enabled(e, 0);
    e_render(e, present, NULL);
    return e;
}

static int a_driver(e_engine *e, int lane)
{
    e_fx x, z;
    e_angle h;
    int vi, ci;
    e_road_lane_point(D, lane, E_FX(2), &x, &z, &h);
    vi = e_vehicle_spawn(e, G_VEHICLE_CAR, x, z, h, 0);
    E_REQUIRE(vi >= 0);
    ci = e_actor_spawn(e, G_ACTOR_PEDESTRIAN, x, z, h, E_CTRL_AI, 0);
    E_REQUIRE(ci >= 0);
    E_REQUIRE(e_vehicle_try_enter(e, ci) == vi);
    return vi;
}

static void drive_frame(e_engine *e, int vi, int f)
{
    e_vehicle *v = e_vehicle_get(e, vi);
    e_actor *d = e_actor_get(e, v->driver);
    if (f % 6 == 0) e_ai_drive(e, v, d);
    e_vehicle_step(e, v, &d->intent, DT);
}

/* Metres from the nearest lane or junction: 0 inside a junction. */
static double off_road(const e_vehicle *v)
{
    double best = 1e9, x = TO_D(v->body.x), z = TO_D(v->body.z);
    int i;
    for (i = 0; i < e_road_node_count(D); i++) {
        const e_road_node *n = e_road_node_at(D, i);
        double d = hypot(x - n->x / 16.0, z - n->z / 16.0) - n->radius / 16.0;
        if (d < best) best = d;
    }
    for (i = 0; i < e_road_lane_count(D); i++) {
        const e_road_lane *l = e_road_lane_at(D, i);
        double ax = l->x0 / 16.0, az = l->z0 / 16.0, dx = l->x1 / 16.0 - ax, dz = l->z1 / 16.0 - az;
        double t = ((x - ax) * dx + (z - az) * dz) / (dx * dx + dz * dz), d;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        d = hypot(x - ax - t * dx, z - az - t * dz) - l->width / 32.0;
        if (d < best) best = d;
    }
    return best > 0 ? best : 0;
}

E_TEST(the_graph_has_every_kind_of_road)
{
    int i, one_way = 0, odd = 0;
    E_CHECK_EQ_INT(e_road_node_count(D), 8);
    E_CHECK_EQ_INT(e_road_lane_count(D), 20);
    for (i = 0; i < e_road_lane_count(D); i++) {
        const e_road_lane *l = e_road_lane_at(D, i);
        e_fx x, z, along = -1;
        e_angle h;
        one_way += l->reverse == E_ROAD_NO_LANE;
        odd += (l->heading & 0x3FFF) != 0;
        e_road_lane_point(D, i, E_ROAD_POS_TO_FX(l->length) / 2, &x, &z, &h);
        E_CHECK_EQ_INT(e_road_nearest_lane(D, x, E_FX_ONE / 4, z, h, E_FX(2), &along), i);
        /* Not from a bridge above it. */
        E_CHECK_EQ_INT(e_road_nearest_lane(D, x, E_FX(8), z, h, E_FX(2), NULL), E_ROAD_NONE);
    }
    E_CHECK_EQ_INT(one_way, 2);
    E_CHECK(odd > 10);
}

/* One car, three minutes, from every lane: it stays on the roads. */
E_TEST(a_driver_stays_on_the_roads)
{
    int lane, f, uturns = 0, total = 0;
    double worst = 0;
    for (lane = 0; lane < e_road_lane_count(D); lane++) {
        e_engine *e = start(31u * (uint32_t)lane + 7u);
        int vi = a_driver(e, lane), last = -1, mode = 0, lanes = 0;
        const e_vehicle *v = e_vehicle_get(e, vi);
        for (f = 0; f < 180 * FPS; f++) {
            double d;
            drive_frame(e, vi, f);
            d = off_road(v);
            if (d > worst) {
                worst = d;
                if (d > 1.0) {
                    printf("  %.2f m off at (%.1f, %.1f), mode %d, lane %d -> %d, speed %.1f\n", d,
                           TO_D(v->body.x), TO_D(v->body.z), v->brain.mode, v->brain.lane,
                           v->brain.next_lane, TO_D(v->speed));
                }
            }
            if (mode == E_AI_DRIVE_UTURN && v->brain.mode == E_AI_DRIVE_LANE) uturns++;
            mode = v->brain.mode;
            lanes += v->brain.lane != last;
            last = v->brain.lane;
        }
        E_CHECK(lanes >= 10);
        total += lanes;
    }
    printf("  %d lanes driven, %d U-turns, at most %.2f m beside the roads\n", total, uturns, worst);
    /* In the wide turns of the sharp junctions; never farther on a lane. */
    E_CHECK(worst < 2.0);
    E_CHECK(uturns > 0);
}

/* Six cars, ten minutes: nobody stands still for long. */
E_TEST(several_drivers_do_not_block_each_other)
{
    e_engine *e = start(99);
    int f, i, worst = 0, still[6] = { 0 };
    double off = 0;
    e_fx px[6] = { 0 }, pz[6] = { 0 };
    for (i = 0; i < 6; i++) (void)a_driver(e, 3 * i);
    for (f = 0; f < 600 * FPS; f++) {
        for (i = 0; i < 6; i++) {
            const e_vehicle *v = e_vehicle_get(e, i);
            drive_frame(e, i, f + i);
            if (off_road(v) > off) off = off_road(v);
            if (f % FPS == 0) {
                still[i] = hypot(TO_D(v->body.x - px[i]), TO_D(v->body.z - pz[i])) < 0.5
                               ? still[i] + 1 : 0;
                if (still[i] > worst) worst = still[i];
                px[i] = v->body.x;
                pz[i] = v->body.z;
            }
        }
    }
    printf("  longest standstill %d s, at most %.2f m beside the roads\n", worst, off);
    E_CHECK(worst <= 25);
    E_CHECK(off < 1.5);
}
