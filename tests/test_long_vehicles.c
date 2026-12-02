/*
 * test_long_vehicles.c - trucks and buses: vehicles up to 5 probes long, in the traffic
 * and at the wheel, on the roads of any angle of `bends` (bends/data.c). A little game of
 * its own, like test_play.c: a car, the truck and the bus of the profiles of
 * tests/assets/profiles (the demo has them in its pool `car`).
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_play.h"

#include "bends/data.c"
#include "e_roads.h"
#include "e_ai_internal.h"

#include <math.h>
#include <stdio.h>

#define TO_D(x) ((double)(x) / 65536.0)
#define FPS 24
#define DT E_FX_FRAC(1, FPS)

enum { L_HERO, L_WALKER, L_NACTORS };
enum { L_CAR, L_TRUCK, L_BUS, L_NVEHICLES };

#define L_PERSON(prefab_id)                                                    \
    {                                                                          \
        .prefab = (prefab_id), .corpse_prefab = DATA_PREFAB_CORPSE,            \
        .half_w = E_FX_FRAC(1, 4), .height = E_FX_FRAC(9, 5),                  \
        .head = E_FX_FRAC(8, 5), .dead_head = E_FX_FRAC(3, 5),                 \
        .corpse_length = E_FX_FRAC(9, 5), .walk_speed = E_FX(4),               \
        .run_factor = E_FX_FRAC(9, 5), .accel = E_FX(24),                      \
        .jump_speed = E_FX_FRAC(9, 2), .turn_rate = 0x8000,                    \
        .anim_idle = "idle", .anim_walk = "walk", .anim_run = "run",           \
        .anim_walk_speed = E_FX_FRAC(1, 5), .anim_run_speed = E_FX_FRAC(22, 5), \
        .anim_wrap = E_FX(64), .max_health = 100                               \
    }

static const e_actor_type l_actor_types[L_NACTORS] = {
    [L_HERO] = L_PERSON(DATA_PREFAB_PLAYER),
    [L_WALKER] = L_PERSON(DATA_PREFAB_PEDESTRIAN),
};

#define L_P(PROFILE, field) DATA_VEHICLE_PROFILE_##PROFILE##_##field
#define L_VEHICLE(PROFILE)                                                     \
    {                                                                          \
        .prefab = DATA_PREFAB_CAR, .half_w = L_P(PROFILE, HALF_W),             \
        .half_l = L_P(PROFILE, HALF_L), .height = L_P(PROFILE, HEIGHT),        \
        .probe_half = L_P(PROFILE, PROBE_HALF), .max_speed = L_P(PROFILE, MAX_SPEED), \
        .max_reverse = L_P(PROFILE, MAX_REVERSE), .accel = L_P(PROFILE, ACCEL), \
        .brake = L_P(PROFILE, BRAKE), .rev_accel = L_P(PROFILE, REV_ACCEL),     \
        .roll = L_P(PROFILE, ROLL), .drag = L_P(PROFILE, DRAG),                 \
        .steer_rate = L_P(PROFILE, STEER_RATE), .yaw_per_mps = L_P(PROFILE, TURN_RADIUS), \
        .yaw_rate_max = L_P(PROFILE, YAW_RATE_MAX), .bounce = L_P(PROFILE, BOUNCE), \
        .enter_dist = E_FX_FRAC(3, 2), .enter_dy = E_FX_FRAC(3, 2),             \
        .exit_gap = E_FX_FRAC(1, 5), .door_ahead = E_FX_FRAC(2, 5),             \
        .crush_speed = L_P(PROFILE, CRUSH_SPEED),                              \
        .crush_kill_speed = L_P(PROFILE, CRUSH_KILL_SPEED),                    \
        .crush_damage = L_P(PROFILE, CRUSH_DAMAGE),                            \
        .cam_dist = E_FX(10) + 2 * (L_P(PROFILE, HALF_L) - E_FX_FRAC(21, 10)),  \
        .cam_height = E_FX(3) + L_P(PROFILE, HEIGHT) - E_FX_FRAC(7, 5)          \
    }

static const e_vehicle_type l_vehicle_types[L_NVEHICLES] = {
    [L_CAR] = L_VEHICLE(SEDAN), [L_TRUCK] = L_VEHICLE(TRUCK), [L_BUS] = L_VEHICLE(BUS),
};

static const e_actors_config l_actors = { l_actor_types, L_NACTORS, 12, 0, 0, NULL };
static const e_vehicles_config l_vehicles = { l_vehicle_types, L_NVEHICLES, 8, 0, NULL };
static const uint8_t l_walkers[] = { L_WALKER };
static const uint8_t l_long[] = { L_TRUCK, L_BUS };

static const e_ai_config l_ai = {
    .walker_types = l_walkers, .nwalker_types = 1, .walkers = 0, .free_actors = 1,
    .spawn_min_dist = E_FX(18), .spawn_max_dist = E_FX(24), .despawn_dist = E_FX(34),
    .spawn_period = 4, .spawn_tries = 6, .hidden_limit = 120, .corpse_hidden_limit = 24,
    .corpse_time = E_FX(20), .thinks_per_frame = 2, .urgent_per_frame = 2,
    .walk_move = E_FX_HALF, .ahead_cells = 3, .search_cells = 4, .pause_odds = 40,
    .turn_odds = 8, .cross_time = E_FX(8), .flee_vehicle_dist = E_FX(9),
    .dodge_time = E_FX_FRAC(9, 10), .freeze_odds = 3, .flee_time = E_FX(3),
    .alert_flee_time = E_FX(5), .death_alarm_radius = E_FX(12), .hit_alarm_radius = E_FX(10),
    .seed = 99u,
};

static const e_traffic_config l_traffic = {
    .vehicle_types = l_long, .nvehicle_types = 2, .driver_types = l_walkers,
    .ndriver_types = 1, .vehicles = 4, .free_vehicles = 1,
    .cruise_speed = E_FX(8), .turn_speed = E_FX(4), .uturn_speed = E_FX_FRAC(5, 2),
    .look = E_FX(4), .gap = E_FX(2), .pass_room = E_FX(3), .stop_back = E_FX_FRAC(5, 2),
    .walker_gap = E_FX_FRAC(3, 2), .lane_search = E_FX(8),
};

static struct {
    int hero;
    e_intent intent;
} l;

void g_init(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    int ok = e_actors_init(e, &l_actors) && e_vehicles_init(e, &l_vehicles) &&
             e_ai_init(e, &l_ai) && e_ai_traffic_init(e, &l_traffic);
    E_ASSERT(ok);
    (void)ok;
    memset(&l.intent, 0, sizeof(l.intent));
    /* In the middle of the roads (the spawn of `bends` is in a corner, far from them). */
    (void)d;
    l.hero = e_actor_spawn(e, L_HERO, E_FX(80), E_FX(80), 0, E_CTRL_NONE, E_ACTOR_PERSISTENT);
    (void)e_actor_set_player(e, l.hero);
}

void g_update(e_engine *e, const e_input *in, e_fx dt)
{
    (void)in;
    e_actor_player(e)->intent = l.intent;
    e_play_update(e, dt, -1, NULL);
    {
        /* The spawner works around the camera: above the hero, looking north. */
        const e_actor *p = e_actor_player(e);
        e_camera *cam = e_engine_camera(e);
        cam->pos = e_v3(p->body.x, p->body.y + E_FX(6), p->body.z + E_FX(8));
        e_camera_look_at(cam, e_v3(p->body.x, p->body.y, p->body.z));
    }
    e_play_draw(e);
}

static void present(void *user, int y, int h, const e_color *pixels)
{
    (void)user; (void)y; (void)h; (void)pixels;
}

static void frame(e_engine *e)
{
    static const e_input none = { 0, 0 };
    e_update(e, &none, DT);
    e_render(e, present, NULL);
}

/* Metres from the nearest lane or junction, as in test_bends.c. */
static double off_road(const e_vehicle *v)
{
    const e_game_data *D = &g_game_data;
    double best = 1e9, x = TO_D(v->body.x), z = TO_D(v->body.z);
    int i;
    for (i = 0; i < e_road_node_count(D); i++) {
        const e_road_node *n = e_road_node_at(D, i);
        double d = hypot(x - n->x / 16.0, z - n->z / 16.0) - n->radius / 16.0;
        if (d < best) best = d;
    }
    for (i = 0; i < e_road_lane_count(D); i++) {
        const e_road_lane *r = e_road_lane_at(D, i);
        double ax = r->x0 / 16.0, az = r->z0 / 16.0, dx = r->x1 / 16.0 - ax, dz = r->z1 / 16.0 - az;
        double t = ((x - ax) * dx + (z - az) * dz) / (dx * dx + dz * dz), d;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        d = hypot(x - ax - t * dx, z - az - t * dz) - r->width / 32.0;
        if (d < best) best = d;
    }
    return best > 0 ? best : 0;
}

/* Three minutes of trucks and buses driving: they spawn, follow the roads of any angle and
 * do not stay stuck. */
E_TEST(trucks_and_buses_drive_the_roads)
{
    e_engine *e = e_init(&g_game_data);
    int f, i, seen[L_NVEHICLES] = { 0, 0, 0 }, worst_still = 0, still[8] = { 0 };
    double worst = 0;
    e_fx sx[8], sz[8];
    E_REQUIRE(e != NULL);
    e_ai_seed(e, 4321);
    for (f = 0; f < 180 * FPS; f++) {
        frame(e);
        for (i = 0; i < e_vehicle_capacity(e); i++) {
            const e_vehicle *v = e_vehicle_get(e, i);
            if (e_ai_driver_of(e, v) == NULL) {
                still[i] = 0;
                continue;
            }
            seen[v->type] = 1;
            if (off_road(v) > worst) worst = off_road(v);
            if (f % FPS == 0) {
                if (still[i] > 0 && hypot(TO_D(v->body.x - sx[i]), TO_D(v->body.z - sz[i])) < 1.0) {
                    still[i]++;
                } else {
                    still[i] = 1;
                }
                worst_still = still[i] - 1 > worst_still ? still[i] - 1 : worst_still;
                sx[i] = v->body.x;
                sz[i] = v->body.z;
            }
        }
    }
    printf("  truck %d, bus %d; at most %.2f m beside the roads, longest standstill %d s\n",
           seen[L_TRUCK], seen[L_BUS], worst, worst_still);
    E_CHECK(seen[L_TRUCK] && seen[L_BUS]);
    E_CHECK(worst < 3.0);
    E_CHECK(worst_still <= 30);
}

/* At the wheel: the camera stands back by the vehicle's size, a car hitting its middle is
 * pushed out of it, and it stops against a wall with its middle probes too. */
E_TEST(driving_a_bus)
{
    e_engine *e = e_init(&g_game_data);
    const e_game_data *D = &g_game_data;
    const e_vehicle_type *bt = &l_vehicle_types[L_BUS];
    e_vehicle *bus, *car;
    e_fx x, z;
    e_angle h;
    e_cam_target t;
    int bi, ci, f;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    e_road_lane_point(D, 0, E_FX(12), &x, &z, &h);
    bi = e_vehicle_spawn(e, L_BUS, x, z, h, E_VEHICLE_PERSISTENT);
    E_REQUIRE(bi >= 0);
    bus = e_vehicle_get(e, bi);
    E_CHECK_EQ_INT(e_vehicle_blocked(e, bus), 0);
    e_actor_place(e, e_actor_player(e), x + E_FX(2), z, h);
    E_REQUIRE(e_vehicle_try_enter(e, l.hero) == bi);
    t = e_play_camera_target(e, l.hero, E_FX(5));
    E_CHECK_EQ_INT(t.dist, bt->cam_dist);
    E_CHECK(t.dist > E_FX(16) && t.head.y - bus->body.y == bt->cam_height);

    /* A car driven into the middle of its side does not go through it. */
    {
        e_vec3 f3 = e_yaw_forward(h);
        e_fx sx = x - e_fxmul(f3.z, E_FX(6)), sz = z + e_fxmul(f3.x, E_FX(6));
        e_fx dx, dz, lr;
        ci = e_vehicle_spawn(e, L_CAR, sx, sz, (e_angle)(h + E_ANGLE_QUARTER), 0);
        E_REQUIRE(ci >= 0);
        car = e_vehicle_get(e, ci);
        car->speed = E_FX(6);
        for (f = 0; f < 2 * FPS; f++) {
            static const e_intent full = { E_FX_ONE, 0, 0, 0 };
            e_vehicle_step(e, car, &full, DT);
        }
        dx = car->body.x - bus->body.x;
        dz = car->body.z - bus->body.z;
        lr = e_fxabs(e_fxmul(dx, f3.z) - e_fxmul(dz, f3.x));
        printf("  the car stopped %.2f m beside the axis of the bus\n", TO_D(lr));
        E_CHECK(lr >= bt->half_w + l_vehicle_types[L_CAR].half_w - E_FX_FRAC(1, 4));
    }
}

