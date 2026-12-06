/*
 * test_play.c - the engine's gameplay modules (e_play.h) used by a game of its
 * own, without any code of the demo game: its own actor and vehicle types (two
 * of each), intent bit, AI settings, hooks and event listener, in the city of
 * data.c. It checks the module lifecycle (what each module costs, what init
 * refuses), the events, the types chosen per entity, the frame's insertion
 * points, the cameras, and a living world.
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_play.h"
#include "e_play_internal.h"
#include "e_ai_internal.h"

#include "city/data.c"

#include <math.h>
#include <stdio.h>

#define FPS 24
#define DT E_FX_FRAC(1, FPS)
#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

/* ------------------------------------------------------------------------- */
/* The little game's definitions                                             */
/* ------------------------------------------------------------------------- */

#define MY_INTENT_WAVE E_INTENT_GAME(7)   /* its own one-shot action */

enum { MY_HERO, MY_STROLLER, MY_NACTORS };
enum { MY_BUGGY, MY_TRUCK, MY_NVEHICLES };

#define MY_ACTORS    10
#define MY_VEHICLES  5

static const e_actor_type my_actor_types[MY_NACTORS] = {
    [MY_HERO] = {
        .prefab = DATA_PREFAB_PLAYER, .corpse_prefab = DATA_PREFAB_CORPSE,
        .half_w = E_FX_FRAC(3, 10), .height = E_FX(2), .head = E_FX_FRAC(9, 5),
        .dead_head = E_FX_HALF, .corpse_length = E_FX(2),
        .walk_speed = E_FX(6), .run_factor = E_FX(2), .accel = E_FX(30),
        .jump_speed = E_FX(6), .turn_rate = 0x6000,
        .anim_idle = "idle", .anim_walk = "walk", .anim_run = "run",
        .anim_walk_speed = E_FX_FRAC(1, 5), .anim_run_speed = E_FX(7),
        .anim_wrap = E_FX(64), .max_health = 200,
    },
    [MY_STROLLER] = {
        .prefab = DATA_PREFAB_PEDESTRIAN, .corpse_prefab = E_NO_PREFAB,
        .half_w = E_FX_FRAC(1, 5), .height = E_FX_FRAC(3, 2), .head = E_FX_FRAC(13, 10),
        .dead_head = E_FX_HALF, .corpse_length = E_FX_FRAC(3, 2),
        .walk_speed = E_FX(3), .run_factor = E_FX_FRAC(3, 2), .accel = E_FX(20),
        .jump_speed = E_FX(3), .turn_rate = 0x8000,
        .anim_idle = NULL, .anim_walk = "walk", .anim_run = NULL,
        .anim_walk_speed = E_FX_FRAC(1, 5), .anim_run_speed = E_FX(4),
        .anim_wrap = E_FX(64), .max_health = 40,
    },
};

#define MY_VEHICLE(half_width, half_length, probe, top, damage)                  \
    {                                                                            \
        .prefab = DATA_PREFAB_CAR, .half_w = (half_width),                       \
        .half_l = (half_length), .height = E_FX(2), .probe_half = (probe),       \
        .max_speed = E_FX(top), .max_reverse = E_FX(3), .accel = E_FX(5),        \
        .brake = E_FX(10), .rev_accel = E_FX(4), .roll = E_FX(2),                \
        .drag = E_FX_FRAC(1, 50), .steer_rate = E_FX(4),                         \
        .yaw_per_mps = 10430 / 5, .yaw_rate_max = 0x4000,                        \
        .bounce = E_FX_FRAC(1, 4), .enter_dist = E_FX(2), .enter_dy = E_FX(1),   \
        .exit_gap = E_FX_FRAC(1, 4), .door_ahead = E_FX_HALF,                    \
        .crush_speed = E_FX(2), .crush_kill_speed = E_FX(8),                     \
        .crush_damage = (damage), .cam_dist = E_FX(8), .cam_height = E_FX(2)     \
    }

static const e_vehicle_type my_vehicle_types[MY_NVEHICLES] = {
    [MY_BUGGY] = MY_VEHICLE(E_FX_FRAC(4, 5), E_FX(2), E_FX_FRAC(7, 10), 12, 6),
    [MY_TRUCK] = MY_VEHICLE(E_FX(1), E_FX_FRAC(5, 2), E_FX_FRAC(9, 10), 7, 10),
};

static const e_actors_config my_actors = { my_actor_types, MY_NACTORS, MY_ACTORS,
                                           MY_INTENT_WAVE, 0, NULL };
static const e_vehicles_config my_vehicles = { my_vehicle_types, MY_NVEHICLES, MY_VEHICLES, 0,
                                              NULL };

static const uint8_t my_walkers[] = { MY_STROLLER, MY_HERO };
static const uint8_t my_traffic_types[] = { MY_BUGGY, MY_TRUCK };

static const e_ai_config my_ai = {
    .walker_types = my_walkers, .nwalker_types = 2, .walkers = 6, .free_actors = 2,
    .spawn_min_dist = E_FX(18), .spawn_max_dist = E_FX(24), .despawn_dist = E_FX(34),
    .spawn_period = 3, .spawn_tries = 8, .hidden_limit = 60, .corpse_hidden_limit = 10,
    .corpse_time = E_FX(5), .thinks_per_frame = 2, .urgent_per_frame = 2,
    .walk_move = E_FX_FRAC(1, 2), .ahead_cells = 3, .search_cells = 4,
    .pause_odds = 40, .turn_odds = 8, .cross_time = E_FX(6),
    .flee_vehicle_dist = E_FX(8), .dodge_time = E_FX_ONE, .flee_player_dist = 0, .flee_time = E_FX(2),
    .alert_flee_time = E_FX(4), .death_alarm_radius = E_FX(10),
    .hit_alarm_radius = E_FX(8), .seed = 12345u,
};

static const e_traffic_config my_traffic = {
    .vehicle_types = my_traffic_types, .nvehicle_types = 2,
    .driver_types = my_walkers, .ndriver_types = 1,
    .vehicles = 3, .free_vehicles = 1,
    .cruise_speed = E_FX(6), .turn_speed = E_FX(3), .uturn_speed = E_FX(2),
    .look = E_FX(4), .gap = E_FX(2), .pass_room = E_FX(3),
    .stop_back = E_FX(2), .walker_gap = E_FX(2), .lane_search = E_FX(8),
};

static const e_follow_cam_config my_camera = {
    .distance = E_FX(5), .elevations = { E_ANGLE_DEG(20), E_ANGLE_DEG(60) },
    .nelevations = 2, .min_dist = E_FX(1), .wall_margin = E_FX_HALF,
    .floor_gap = E_FX_FRAC(3, 10), .clearance = E_FX_FRAC(3, 10),
    .pull_step = E_FX_FRAC(1, 4), .look_up = 0, .orbit_rate = 0x4000,
    .rate_focus = E_FX(10), .rate_yaw = E_FX(4), .rate_elev = E_FX(2),
    .rate_dist = E_FX(3),
};

/* ------------------------------------------------------------------------- */
/* The little game                                                           */
/* ------------------------------------------------------------------------- */

/* Which modules g_init starts. */
enum { START_NOTHING, START_ACTORS, START_WALKERS, START_ALL };

#define MAX_LOG 512

static struct {
    int            start;
    int            player;
    e_follow_cam   cam;
    e_intent       intent;      /* what g_update gives the player */
    int            frozen;
    /* Its own per-actor data, indexed by slot. */
    uint32_t       waves[MY_ACTORS];
    /* The hooks' calls. */
    int            swallow_use;
    uint32_t       acted, done;
    /* The listener's log. */
    e_play_event   log[MAX_LOG];
    uint32_t       count[E_PLAY_VEHICLE_HIT + 1];
    int            nlog;
    int            listener_user_ok;
    /* What g_init saw. */
    int            refused;
    int            accepted;
} my;

static void my_on_event(e_engine *e, const e_play_event *ev, void *user)
{
    (void)e;
    if (user != &my) my.listener_user_ok = 0;
    if (ev->kind == E_PLAY_ACTOR_SPAWNED) my.waves[ev->actor] = 0;
    my.count[ev->kind]++;
    if (my.nlog < MAX_LOG) my.log[my.nlog++] = *ev;
}

static int my_acted(e_engine *e, int actor, void *user)
{
    const e_actor *a = e_actor_get(e, actor);
    (void)user;
    my.acted++;
    if (a->intent.buttons & MY_INTENT_WAVE) my.waves[actor]++;
    return my.swallow_use;
}

static void my_done(e_engine *e, e_fx dt, void *user)
{
    (void)e;
    (void)dt;
    (void)user;
    my.done++;
}

static const e_play_hooks my_hooks = { my_acted, my_done, &my };

/* Everything init must refuse, then the real thing. */
static void my_start_all(e_engine *e)
{
    static const e_actors_config no_types = { NULL, 1, 4, 0, 0, NULL };
    static const e_actors_config too_many = { my_actor_types, MY_NACTORS, E_MAX_ACTORS + 1, 0, 0,
                                              NULL };
    static const uint8_t no_such_type[] = { MY_HERO, MY_NACTORS };
    static const e_type_pool bad_picks = { no_such_type, 2, MY_HERO, 1 };
    static const e_type_pool bad_range = { NULL, 0, 1, MY_NACTORS };
    static const e_actors_config bad_pool = { my_actor_types, MY_NACTORS, MY_ACTORS, 0, 1,
                                              &bad_picks };
    static const e_vehicles_config bad_cars = { my_vehicle_types, MY_NVEHICLES, MY_VEHICLES, 1,
                                                &bad_range };
    static const e_vehicle_type long_type =
        MY_VEHICLE(E_FX(1), E_FX(6), E_FX(1), 10, 1);          /* half_l > 5 probes */
    static const e_vehicle_type fast_type =
        MY_VEHICLE(E_FX(1), E_FX(2), E_FX_FRAC(9, 10), 41, 1);  /* would tunnel */
    static const e_vehicles_config too_long = { &long_type, 1, 4, 0, NULL };
    static const e_vehicles_config too_fast = { &fast_type, 1, 4, 0, NULL };
    static const uint8_t unknown_type[] = { MY_NACTORS };
    static e_ai_config bad_ai;
    static e_traffic_config bad_traffic;

    my.refused = !e_vehicles_init(e, &my_vehicles) && !e_ai_init(e, &my_ai) &&
                 !e_ai_traffic_init(e, &my_traffic) && !e_actors_init(e, NULL) &&
                 !e_actors_init(e, &no_types) && !e_actors_init(e, &bad_pool) && !e_actors_init(e, &too_many);
    my.accepted = e_actors_init(e, &my_actors);
    my.refused &= !e_actors_init(e, &my_actors) && !e_vehicles_init(e, &too_long) &&
                  !e_vehicles_init(e, &too_fast) && !e_vehicles_init(e, &bad_cars) && !e_ai_traffic_init(e, &my_traffic);
    if (my.start >= START_WALKERS) {
        bad_ai = my_ai;
        bad_ai.walker_types = unknown_type;
        bad_ai.nwalker_types = 1;
        my.refused &= !e_ai_init(e, &bad_ai);
        bad_ai = my_ai;
        bad_ai.spawn_max_dist = bad_ai.spawn_min_dist;
        my.refused &= !e_ai_init(e, &bad_ai);
    }
    if (my.start >= START_ALL) {
        my.accepted &= e_vehicles_init(e, &my_vehicles);
        my.refused &= !e_vehicles_init(e, &my_vehicles) && !e_ai_traffic_init(e, &my_traffic);
    }
    if (my.start >= START_WALKERS) {
        my.accepted &= e_ai_init(e, &my_ai);
        my.refused &= !e_ai_init(e, &my_ai);
    }
    if (my.start >= START_ALL) {
        bad_traffic = my_traffic;
        bad_traffic.driver_types = unknown_type;
        my.refused &= !e_ai_traffic_init(e, &bad_traffic);
        my.accepted &= e_ai_traffic_init(e, &my_traffic);
        my.refused &= !e_ai_traffic_init(e, &my_traffic);
    }
}

void g_init(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    my.player = -1;
    my.frozen = -1;
    my.swallow_use = 0;
    my.acted = my.done = 0;
    my.nlog = 0;
    my.listener_user_ok = 1;
    memset(my.count, 0, sizeof(my.count));
    memset(&my.intent, 0, sizeof(my.intent));
    if (my.start == START_NOTHING) return;
    my_start_all(e);
    e_play_set_listener(e, my_on_event, &my);
    e_follow_cam_init(&my.cam, &my_camera, d);
    my.player = e_actor_spawn(e, MY_HERO, d->spawn_pos[0], d->spawn_pos[2], d->spawn_yaw,
                              E_CTRL_NONE, E_ACTOR_PERSISTENT);
    e_actor_set_player(e, my.player);
}

void g_update(e_engine *e, const e_input *in, e_fx dt)
{
    e_actor *me = e_actor_player(e);
    e_cam_target t;
    (void)in;
    if (me != NULL && !(me->flags & E_ACTOR_DEAD)) me->intent = my.intent;
    e_play_update(e, dt, my.frozen, &my_hooks);
    if (me != NULL) {
        t = e_play_camera_target(e, e_actors_player(e), my.cam.full_dist);
        e_follow_cam_update(&my.cam, &my_camera, e_engine_world(e), e_engine_camera(e), &t, 0,
                            dt);
    }
    e_play_draw(e);
}

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static void present_none(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    (void)y;
    (void)h;
    (void)pixels;
}

static void run(e_engine *e, int frames)
{
    static const e_input none = { 0, 0 };
    int i;
    for (i = 0; i < frames; i++) {
        e_update(e, &none, DT);
        e_render(e, present_none, NULL);
    }
}

static e_engine *start(int modules)
{
    e_engine *e;
    my.start = modules;
    e = e_init(&g_game_data);
    if (e != NULL) e_render(e, present_none, NULL);   /* active chunks */
    return e;
}

/* The last event of kind `kind`, or NULL. */
static const e_play_event *last_event(int kind)
{
    int i;
    for (i = my.nlog - 1; i >= 0; i--) {
        if (my.log[i].kind == kind) return &my.log[i];
    }
    return NULL;
}

/* A stroller on the middle road (z = 108 is its centre), `east` metres east of
 * the spawn point. */
static int stroller(e_engine *e, double east)
{
    return e_actor_spawn(e, MY_STROLLER, g_game_data.spawn_pos[0] + FX(east),
                         g_game_data.spawn_pos[2] + FX(2), 0, E_CTRL_SCRIPT, 0);
}

/* ------------------------------------------------------------------------- */
/* Modules                                                                   */
/* ------------------------------------------------------------------------- */

E_TEST(a_module_not_started_costs_nothing)
{
    uint32_t none, actors, walkers, all;
    const e_stats *st;
    e_engine *e = start(START_NOTHING);
    E_REQUIRE(e != NULL);
    st = e_get_stats(e);
    none = st->heap_persistent_used;
    /* Every function is safe without the modules. */
    E_CHECK_EQ_INT(e_actor_spawn(e, 0, 0, 0, 0, E_CTRL_NONE, 0), -1);
    E_CHECK(e_actor_get(e, 0) == NULL);
    E_CHECK_EQ_INT(e_actor_count(e), 0);
    E_CHECK_EQ_INT(e_actor_capacity(e), 0);
    E_CHECK_EQ_INT(e_actors_player(e), -1);
    E_CHECK_EQ_INT(e_vehicle_spawn(e, 0, 0, 0, 0, 0), -1);
    E_CHECK(e_vehicle_get(e, 0) == NULL);
    E_CHECK_EQ_INT(e_vehicle_count(e), 0);
    E_CHECK_EQ_INT(e_vehicle_try_enter(e, 0), -1);
    e_ai_alert(e, 0, 0, E_FX(10));
    e_ai_clear(e);
    e_ai_reset(e);
    e_ai_set_enabled(e, 1);
    e_play_reset(e);
    run(e, 3);
    E_CHECK_EQ_INT(my.done, 3);

    e = start(START_ACTORS);
    E_REQUIRE(e != NULL);
    actors = e_get_stats(e)->heap_persistent_used;
    E_CHECK(my.accepted);
    E_CHECK(my.refused);
    E_CHECK_EQ_INT(e_vehicle_capacity(e), 0);
    run(e, 3);
    e = start(START_WALKERS);
    E_REQUIRE(e != NULL);
    walkers = e_get_stats(e)->heap_persistent_used;
    E_CHECK(my.accepted);
    E_CHECK(my.refused);
    run(e, 3 * FPS);
    E_CHECK_EQ_INT(e_vehicle_count(e), 0);
    E_CHECK(e_actor_count(e) > 1);          /* walkers came, without vehicles */
    e = start(START_ALL);
    E_REQUIRE(e != NULL);
    all = e_get_stats(e)->heap_persistent_used;
    E_CHECK(my.accepted);
    E_CHECK(my.refused);
    /* Too late once e_init is over. */
    E_CHECK(!e_actors_init(e, &my_actors));
    E_CHECK(!e_vehicles_init(e, &my_vehicles));

    printf("  persistent heap: %u B alone, +%u actors (%d), +%u walkers, +%u vehicles (%d) "
           "and traffic\n", none, actors - none, MY_ACTORS, walkers - actors, all - walkers,
           MY_VEHICLES);
    E_CHECK(actors - none >= MY_ACTORS * sizeof(e_actor));
    E_CHECK(actors - none <= MY_ACTORS * sizeof(e_actor) + 48);
    E_CHECK(walkers - actors >= MY_ACTORS &&
            walkers - actors <= MY_ACTORS * (1 + sizeof(e_ai_walker)) + sizeof(struct e_ai) + 32);
    E_CHECK(all - walkers >= MY_VEHICLES * sizeof(e_vehicle));
    E_CHECK(all - walkers <= MY_VEHICLES * sizeof(e_vehicle) + 96);
}

/* ------------------------------------------------------------------------- */
/* Types, events, hooks                                                      */
/* ------------------------------------------------------------------------- */

E_TEST(each_entity_follows_its_type)
{
    e_engine *e = start(START_ALL);
    e_actor *hero, *s;
    e_vehicle *buggy, *truck;
    e_intent go;
    int i, is, ib, it;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    hero = e_actor_player(e);
    is = stroller(e, 6);
    E_REQUIRE(is >= 0);
    s = e_actor_get(e, is);
    E_CHECK_EQ_INT(hero->type, MY_HERO);
    E_CHECK_EQ_INT(hero->prefab, DATA_PREFAB_PLAYER);
    E_CHECK_EQ_INT(hero->health, 200);
    E_CHECK_EQ_INT(hero->body.height, E_FX(2));
    E_CHECK_EQ_INT(s->prefab, DATA_PREFAB_PEDESTRIAN);
    E_CHECK_EQ_INT(s->health, 40);
    E_CHECK_EQ_INT(s->body.half_w, E_FX_FRAC(1, 5));
    E_CHECK(e_actor_type_of(e, s) == &my_actor_types[MY_STROLLER]);
    E_CHECK_EQ_INT(e_actor_spawn(e, MY_NACTORS, 0, 0, 0, E_CTRL_NONE, 0), -1);
    E_CHECK_EQ_INT(e_actor_spawn(e, -1, 0, 0, 0, E_CTRL_NONE, 0), -1);

    memset(&go, 0, sizeof(go));
    go.move = E_FX_ONE;
    my.intent = go;
    s->intent = go;
    run(e, FPS);
    E_CHECK_EQ_INT(hero->speed, E_FX(6));
    E_CHECK_EQ_INT(s->speed, E_FX(3));

    /* Two vehicles, each with its own size and top speed. */
    ib = e_vehicle_spawn(e, MY_BUGGY, FX(150), FX(106), E_ANGLE_3QUARTER, 0);
    it = e_vehicle_spawn(e, MY_TRUCK, FX(150), FX(110), E_ANGLE_3QUARTER, 0);
    E_REQUIRE(ib >= 0 && it >= 0);
    E_CHECK_EQ_INT(e_vehicle_spawn(e, MY_NVEHICLES, 0, 0, 0, 0), -1);
    buggy = e_vehicle_get(e, ib);
    truck = e_vehicle_get(e, it);
    E_CHECK_EQ_INT(buggy->body.half_w, E_FX_FRAC(4, 5));
    E_CHECK_EQ_INT(truck->body.half_w, E_FX(1));
    E_CHECK_EQ_INT(e_vehicle_blocked(e, buggy), 0);
    for (i = 0; i < 4 * FPS; i++) {
        e_vehicle_step(e, buggy, &go, DT);
        e_vehicle_step(e, truck, &go, DT);
    }
    E_CHECK_EQ_INT(buggy->speed, E_FX(12));
    E_CHECK_EQ_INT(truck->speed, E_FX(7));
}

E_TEST(events_tell_what_happens)
{
    e_engine *e = start(START_ALL);
    const e_play_event *ev;
    e_actor *hero, *s;
    e_vehicle *v;
    e_cam_target t;
    int iv, is, f, hero_i;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    hero_i = my.player;
    hero = e_actor_player(e);
    E_CHECK_EQ_INT(my.count[E_PLAY_ACTOR_SPAWNED], 1);
    ev = last_event(E_PLAY_PLAYER_CHANGED);
    E_REQUIRE(ev != NULL);
    E_CHECK_EQ_INT(ev->actor, hero_i);
    E_CHECK_EQ_INT(ev->other, -1);

    /* A buggy next to the hero, who gets in. */
    iv = e_vehicle_spawn(e, MY_BUGGY, hero->body.x, hero->body.z + FX(1.8), E_ANGLE_3QUARTER, 0);
    E_REQUIRE(iv >= 0);
    v = e_vehicle_get(e, iv);
    E_CHECK_EQ_INT(last_event(E_PLAY_VEHICLE_SPAWNED)->vehicle, iv);
    memset(&my.intent, 0, sizeof(my.intent));
    my.intent.buttons = E_INTENT_USE;
    run(e, 1);
    E_REQUIRE(hero->flags & E_ACTOR_IN_VEHICLE);
    ev = last_event(E_PLAY_VEHICLE_ENTERED);
    E_REQUIRE(ev != NULL);
    E_CHECK_EQ_INT(ev->actor, hero_i);
    E_CHECK_EQ_INT(ev->vehicle, iv);
    E_CHECK(v->flags & E_VEHICLE_LAST_DRIVEN);
    /* The camera target is the vehicle type's. */
    t = e_play_camera_target(e, hero_i, E_FX(5));
    E_CHECK_EQ_INT(t.dist, E_FX(8));
    E_CHECK_EQ_INT(t.head.y, v->body.y + E_FX(2));

    /* Driving at a stroller 9 m ahead: hit, hurt. */
    memset(&my.intent, 0, sizeof(my.intent));
    my.intent.move = E_FX_FRAC(1, 3);             /* 4 m/s */
    v->speed = E_FX(4);
    is = e_actor_spawn(e, MY_STROLLER, v->body.x + FX(9), v->body.z, 0, E_CTRL_SCRIPT, 0);
    E_REQUIRE(is >= 0);
    s = e_actor_get(e, is);
    for (f = 0; f < 3 * FPS && my.count[E_PLAY_VEHICLE_HIT] == 0; f++) run(e, 1);
    E_CHECK_EQ_INT(my.count[E_PLAY_VEHICLE_HIT], 1);
    ev = last_event(E_PLAY_VEHICLE_HIT);
    E_REQUIRE(ev != NULL);
    E_CHECK_EQ_INT(ev->actor, is);
    E_CHECK_EQ_INT(ev->other, hero_i);
    E_CHECK_EQ_INT(ev->vehicle, iv);
    E_CHECK_NEAR(TO_D(ev->value), 4.0, 0.2);
    ev = last_event(E_PLAY_ACTOR_HURT);
    E_REQUIRE(ev != NULL);
    E_CHECK_EQ_INT(ev->actor, is);
    E_CHECK_EQ_INT(ev->other, hero_i);
    E_CHECK_EQ_INT(ev->value, 40 - s->health);
    E_CHECK(s->health < 40 && s->health > 0);
    E_CHECK_EQ_INT(my.count[E_PLAY_ACTOR_DIED], 0);

    /* Dying at the wheel: out of the vehicle first, then dead. */
    my.nlog = 0;
    e_actor_kill(e, hero_i, is);
    E_CHECK_EQ_INT(my.nlog, 2);
    E_CHECK_EQ_INT(my.log[0].kind, E_PLAY_VEHICLE_LEFT);
    E_CHECK_EQ_INT(my.log[0].actor, hero_i);
    E_CHECK_EQ_INT(my.log[0].vehicle, iv);
    E_CHECK_EQ_INT(my.log[1].kind, E_PLAY_ACTOR_DIED);
    E_CHECK_EQ_INT(my.log[1].other, is);
    E_CHECK_EQ_INT(my.log[1].value, E_DEATH_KILLED);
    E_CHECK_EQ_INT(v->driver, -1);
    /* A hit of all the health left sends the death only. */
    my.nlog = 0;
    E_CHECK_EQ_INT(e_actor_damage(e, is, 1000, -1), 1);
    E_CHECK_EQ_INT(my.nlog, 1);
    E_CHECK_EQ_INT(my.log[0].kind, E_PLAY_ACTOR_DIED);
    /* Drowning: no attacker, its own cause. */
    e_actor_revive(e, is);
    my.nlog = 0;
    e_actor_drown(e, is);
    E_CHECK_EQ_INT(my.nlog, 1);
    E_CHECK_EQ_INT(my.log[0].kind, E_PLAY_ACTOR_DIED);
    E_CHECK_EQ_INT(my.log[0].other, -1);
    E_CHECK_EQ_INT(my.log[0].value, E_DEATH_DROWNED);

    my.nlog = 0;
    e_actor_revive(e, hero_i);
    E_CHECK_EQ_INT(my.log[0].kind, E_PLAY_ACTOR_REVIVED);
    E_CHECK_EQ_INT(hero->health, 200);

    /* Removals: told before the slot is cleared; the seat is emptied. */
    e_actor_place(e, hero, v->body.x, v->body.z + FX(1.5), 0);
    E_CHECK_EQ_INT(e_vehicle_try_enter(e, hero_i), iv);
    E_CHECK_EQ_INT(e_actor_set_player(e, is), 0);   /* a corpse */
    e_actor_revive(e, is);
    E_CHECK_EQ_INT(e_actor_set_player(e, is), 1);
    E_CHECK_EQ_INT(last_event(E_PLAY_PLAYER_CHANGED)->other, hero_i);
    hero->flags &= (uint8_t)~E_ACTOR_PERSISTENT;
    my.nlog = 0;
    E_CHECK_EQ_INT(e_actor_remove(e, hero_i), 1);
    E_CHECK_EQ_INT(my.log[0].kind, E_PLAY_ACTOR_REMOVING);
    E_CHECK_EQ_INT(my.log[0].vehicle, iv);
    E_CHECK_EQ_INT(v->driver, -1);
    my.nlog = 0;
    E_CHECK_EQ_INT(e_vehicle_remove(e, iv), 1);
    E_CHECK_EQ_INT(my.log[0].kind, E_PLAY_VEHICLE_REMOVING);
    E_CHECK(my.listener_user_ok);
}

E_TEST(the_frame_has_the_games_insertion_points)
{
    e_engine *e = start(START_ALL);
    e_actor *hero;
    e_vehicle *v;
    e_fx x, z;
    int iv;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    hero = e_actor_player(e);
    run(e, 5);
    E_CHECK_EQ_INT(my.done, 5);
    E_CHECK_EQ_INT(my.acted, 5);                /* the hero, once a frame */

    /* The game's one-shot bit is seen once, then cleared by the engine. */
    my.intent.buttons = MY_INTENT_WAVE;
    run(e, 1);
    E_CHECK_EQ_INT(my.waves[my.player], 1);
    E_CHECK_EQ_INT(hero->intent.buttons, 0);

    /* A USE the game handles does not enter the vehicle. */
    iv = e_vehicle_spawn(e, MY_BUGGY, hero->body.x, hero->body.z + FX(1.8), E_ANGLE_3QUARTER, 0);
    E_REQUIRE(iv >= 0);
    v = e_vehicle_get(e, iv);
    my.swallow_use = 1;
    my.intent.buttons = E_INTENT_USE;
    run(e, 1);
    E_CHECK(!(hero->flags & E_ACTOR_IN_VEHICLE));
    my.swallow_use = 0;

    /* A frozen actor is not moved, nor the vehicle it drives. */
    my.frozen = my.player;
    x = hero->body.x;
    memset(&my.intent, 0, sizeof(my.intent));
    my.intent.move = E_FX_ONE;
    run(e, FPS);
    E_CHECK_EQ_INT(hero->body.x, x);
    E_CHECK_EQ_INT(e_vehicle_try_enter(e, my.player), iv);
    v->speed = E_FX(5);
    z = v->body.x;
    run(e, FPS);
    E_CHECK_EQ_INT(v->body.x, z);
    my.frozen = -1;
    run(e, FPS);
    E_CHECK(v->body.x > z + FX(3));

    /* A reset empties every pool and keeps the modules. */
    e_play_reset(e);
    E_CHECK_EQ_INT(e_actor_count(e), 0);
    E_CHECK_EQ_INT(e_vehicle_count(e), 0);
    E_CHECK_EQ_INT(e_actors_player(e), -1);
    run(e, 2);
}

/* ------------------------------------------------------------------------- */
/* Cameras                                                                   */
/* ------------------------------------------------------------------------- */

E_TEST(the_cameras_work_on_their_own)
{
    e_engine *e = start(START_NOTHING);
    e_follow_cam f;
    e_camera cam, fly;
    e_fly_cam_config fc = { E_FX(10), 0x4000 };
    e_fly_cam_input in;
    e_cam_target t;
    int i;
    E_REQUIRE(e != NULL);
    e_follow_cam_init(&f, &my_camera, &g_game_data);
    E_CHECK_EQ_INT(f.full_dist, E_FX(5));
    t.head = e_v3(g_game_data.spawn_pos[0], E_FX(2), g_game_data.spawn_pos[2]);
    t.heading = E_ANGLE_3QUARTER;               /* east */
    t.dist = f.full_dist;
    memset(&cam, 0, sizeof(cam));
    e_follow_cam_update(&f, &my_camera, e_engine_world(e), &cam, &t, 0, 0);
    E_CHECK_NEAR(TO_D(t.head.x - cam.pos.x), 5.0 * cos(20.0 * 3.14159265 / 180), 0.02);
    E_CHECK_NEAR(TO_D(cam.pos.y - t.head.y), 5.0 * sin(20.0 * 3.14159265 / 180), 0.02);
    E_CHECK_NEAR(TO_D(cam.pos.z), TO_D(t.head.z), 0.02);
    /* Orbit: a quarter turn per second. */
    for (i = 0; i < 2 * FPS; i++) {
        e_follow_cam_update(&f, &my_camera, e_engine_world(e), &cam, &t,
                            i < FPS ? E_FX_ONE : 0, DT);
    }
    E_CHECK(abs((int16_t)(e_angle)(f.orbit - E_ANGLE_QUARTER)) < E_ANGLE_DEG(2));
    e_follow_cam_cut(&f);
    E_CHECK_EQ_INT(f.orbit, 0);
    E_CHECK_EQ_INT(f.snap, 1);

    memset(&fly, 0, sizeof(fly));
    memset(&in, 0, sizeof(in));
    in.move = E_FX_ONE;                         /* north, 10 m/s */
    in.rise = -E_FX_HALF;
    e_fly_cam_update(&fly, &fc, &in, E_FX_ONE);
    E_CHECK_NEAR(TO_D(fly.pos.z), -10.0, 0.01);
    E_CHECK_NEAR(TO_D(fly.pos.y), -5.0, 0.01);
    in.move = in.rise = 0;
    in.turn = E_FX_ONE;
    in.pitch = E_FX(5);                         /* clamped to 1 */
    e_fly_cam_update(&fly, &fc, &in, E_FX_ONE);
    E_CHECK_EQ_INT(fly.yaw, E_ANGLE_QUARTER);
    E_CHECK_EQ_INT(fly.pitch, e_camera_clamp_pitch(E_ANGLE_QUARTER));
}

/* ------------------------------------------------------------------------- */
/* Pools of types                                                            */
/* ------------------------------------------------------------------------- */

/* A pool is drawn from by weight, and a spawner may name one of its types. */
E_TEST(pools_are_drawn_from_by_weight)
{
    static const uint8_t picks[] = { MY_BUGGY, MY_BUGGY, MY_BUGGY, MY_TRUCK };
    static const e_type_pool pools[] = { { picks, 4, MY_BUGGY, 2 }, { NULL, 0, MY_BUGGY, 0 } };
    e_engine *e = start(START_ALL);
    int i, n[2] = { 0, 0 }, trucks = 0;
    E_REQUIRE(e != NULL);
    e_ai_clear(e);
    E_REQUIRE(e_vehicle_count(e) == 0);
    for (i = 0; i < 4000; i++) {
        int t = e_play__pool_type(e, 1, pools, 2, 0, 0);
        E_REQUIRE(t == MY_BUGGY || t == MY_TRUCK);
        n[t == MY_TRUCK]++;
    }
    E_CHECK(n[1] > 850 && n[1] < 1150);             /* 1 in 4 */

    /* With a buggy there, a buggy is drawn again once: 1 - 9/16 are trucks. */
    E_REQUIRE(e_vehicle_spawn(e, MY_BUGGY, E_FX(30), E_FX(30), 0, 0) >= 0);
    for (i = 0; i < 4000; i++) trucks += e_play__pool_type(e, 1, pools, 2, 0, 0) == MY_TRUCK;
    E_CHECK(trucks > 1600 && trucks < 1900);

    /* Chosen; out of the pool; an empty pool; no such pool; no pools. */
    E_CHECK_EQ_INT(e_play__pool_type(e, 1, pools, 2, 0, 1), MY_BUGGY);
    E_CHECK_EQ_INT(e_play__pool_type(e, 1, pools, 2, 0, 2), MY_TRUCK);
    E_CHECK_EQ_INT(e_play__pool_type(e, 1, pools, 2, 0, 3), -1);
    E_CHECK_EQ_INT(e_play__pool_type(e, 1, pools, 2, 1, 0), -1);
    E_CHECK_EQ_INT(e_play__pool_type(e, 1, pools, 2, 2, 0), -1);
    E_CHECK_EQ_INT(e_play__pool_type(e, 1, NULL, 0, MY_TRUCK, 0), MY_TRUCK);
}

/* ------------------------------------------------------------------------- */
/* A living world                                                            */
/* ------------------------------------------------------------------------- */

E_TEST(a_living_world_from_the_definitions_alone)
{
    e_engine *e = start(START_ALL);
    int f, i, max_actors = 0, max_cars = 0, drivers = 0;
    unsigned actor_types = 0, vehicle_types = 0;
    uint32_t dropped = 0;
    E_REQUIRE(e != NULL);
    for (f = 0; f < 90 * FPS; f++) {
        int walkers = 0;
        /* The hero strolls east and turns now and then. */
        memset(&my.intent, 0, sizeof(my.intent));
        my.intent.move = E_FX_HALF;
        if ((f / (7 * FPS)) % 2 == 1 && f % (7 * FPS) < FPS) my.intent.turn = E_FX_HALF;
        run(e, 1);
        dropped += e_get_stats(e)->tris_dropped;
        for (i = 0; i < MY_ACTORS; i++) {
            const e_actor *a = e_actor_get(e, i);
            if (!(a->flags & E_ACTOR_ACTIVE) || a->ctrl != E_CTRL_AI) continue;
            actor_types |= 1u << a->type;
            walkers += e_ai_is_walker(a);
        }
        for (i = 0; i < MY_VEHICLES; i++) {
            const e_vehicle *v = e_vehicle_get(e, i);
            const e_actor *d;
            if (!(v->flags & E_VEHICLE_ACTIVE)) continue;
            vehicle_types |= 1u << v->type;
            d = e_ai_driver_of(e, v);
            if (d != NULL) {
                drivers++;
                E_REQUIRE(d->type == MY_STROLLER && d->vehicle == i);
            }
        }
        E_REQUIRE(walkers <= my_ai.walkers);
        if (e_actor_count(e) > max_actors) max_actors = e_actor_count(e);
        if (e_vehicle_count(e) > max_cars) max_cars = e_vehicle_count(e);
    }
    printf("  90 s: %u spawned, %u removed, at most %d actors and %d vehicles, %u deaths\n",
           my.count[E_PLAY_ACTOR_SPAWNED], my.count[E_PLAY_ACTOR_REMOVING], max_actors, max_cars,
           my.count[E_PLAY_ACTOR_DIED]);
    E_CHECK_EQ_INT(actor_types, (1u << MY_HERO) | (1u << MY_STROLLER));
    E_CHECK_EQ_INT(vehicle_types, (1u << MY_BUGGY) | (1u << MY_TRUCK));
    E_CHECK(max_actors <= MY_ACTORS - my_ai.free_actors);
    E_CHECK(max_cars >= 2 && max_cars <= my_traffic.vehicles);
    E_CHECK(drivers > 0);
    E_CHECK(my.count[E_PLAY_ACTOR_REMOVING] > 0);
    E_CHECK_EQ_INT(dropped, 0);
    /* The spawner's own can be cleared; the hero stays. */
    e_ai_clear(e);
    for (i = 0; i < MY_ACTORS; i++) {
        const e_actor *a = e_actor_get(e, i);
        E_CHECK(!(a->flags & E_ACTOR_ACTIVE) || i == my.player);
    }
    E_CHECK_EQ_INT(e_vehicle_count(e), 0);
}
