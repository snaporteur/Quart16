/*
 * g_defs.c - the demo's types and settings for the engine's gameplay modules,
 * from the constants of g_defs.h and the generated data (data.h).
 */
#include "g_defs.h"
#include "g_weapon.h"
#include "data.h"

/* ------------------------------------------------------------------------- */
/* Characters                                                                */
/* ------------------------------------------------------------------------- */

/* What every character shares. */
#define G_CHARACTER_COMMON                                                   \
        .dead_head = G_CAM_DEAD_FOCUS,                                       \
        .anim_idle = "idle", .anim_walk = "walk", .anim_run = "run",         \
        .anim_walk_speed = G_CHAR_ANIM_WALK,                                 \
        .anim_run_speed = G_CHAR_ANIM_RUN, .anim_wrap = G_CHAR_ANIM_WRAP

/* With the constants of g_defs.h. */
#define G_PLAYER_TYPE                                                        \
    {                                                                        \
        G_CHARACTER_COMMON,                                                  \
        .prefab = DATA_OBJECT_PLAYER, .corpse_prefab = DATA_OBJECT_CORPSE,   \
        .half_w = G_CHAR_HALF_W, .height = G_CHAR_HEIGHT,                    \
        .head = G_CHAR_HEAD, .corpse_length = G_CHAR_CORPSE_LENGTH,          \
        .walk_speed = G_WALK_SPEED, .run_factor = G_RUN_FACTOR,              \
        .accel = G_ACCEL, .jump_speed = G_JUMP_SPEED,                        \
        .turn_rate = G_TURN_RATE, .max_health = G_CHAR_MAX_HEALTH            \
    }

/* An object of the pool `pedestrian`, with its profile. */
#define G_ACTOR_(PROFILE, field) DATA_ACTOR_PROFILE_##PROFILE##_##field
#define G_PEDESTRIAN_TYPE(OBJECT, prefab_id, PROFILE)                        \
    {                                                                        \
        G_CHARACTER_COMMON,                                                  \
        .prefab = (prefab_id),                                               \
        .corpse_prefab = G_ACTOR_(PROFILE, CORPSE) != E_NO_PREFAB            \
                             ? G_ACTOR_(PROFILE, CORPSE)                     \
                             : DATA_OBJECT_CORPSE,                           \
        .half_w = G_ACTOR_(PROFILE, HALF_W),                                 \
        .height = G_ACTOR_(PROFILE, HEIGHT),                                 \
        .head = G_ACTOR_(PROFILE, HEAD),                                     \
        .corpse_length = G_ACTOR_(PROFILE, CORPSE_LENGTH),                   \
        .walk_speed = G_ACTOR_(PROFILE, WALK_SPEED),                         \
        .run_factor = G_ACTOR_(PROFILE, RUN_FACTOR),                         \
        .accel = G_ACTOR_(PROFILE, ACCEL),                                   \
        .jump_speed = G_ACTOR_(PROFILE, JUMP_SPEED),                         \
        .turn_rate = G_ACTOR_(PROFILE, TURN_RATE),                           \
        .max_health = G_ACTOR_(PROFILE, MAX_HEALTH)                          \
    },

static const e_actor_type g_actor_types[] = {
    G_PLAYER_TYPE,
#if DATA_POOL_PEDESTRIAN_COUNT > 0
    DATA_POOL_PEDESTRIAN(G_PEDESTRIAN_TYPE)
#else
    G_PLAYER_TYPE,   /* the pedestrians look like the player */
#endif
    DATA_POOL_POLICE(G_PEDESTRIAN_TYPE)
};

#define G_PEDESTRIAN_COUNT                                                   \
    (DATA_POOL_PEDESTRIAN_COUNT > 0 ? DATA_POOL_PEDESTRIAN_COUNT : 1)
#define G_ACTOR_POLICE (G_ACTOR_PEDESTRIAN + G_PEDESTRIAN_COUNT)

static const uint8_t g_player_types[] = { G_ACTOR_PLAYER };

#define G_PEDESTRIAN_PICK(i) G_ACTOR_PEDESTRIAN + (i),
static const uint8_t g_walker_types[] = {
#if DATA_POOL_PEDESTRIAN_COUNT > 0
    DATA_POOL_PEDESTRIAN_PICKS(G_PEDESTRIAN_PICK)
#else
    G_ACTOR_PEDESTRIAN
#endif
};

#define G_POLICE_PICK(i) G_ACTOR_POLICE + (i),
static const uint8_t g_police_types[] = {
#if DATA_POOL_POLICE_COUNT > 0
    DATA_POOL_POLICE_PICKS(G_POLICE_PICK)
#else
    G_ACTOR_PLAYER   /* never drawn */
#endif
};

static const e_type_pool g_actor_pools[G_ACTOR_POOLS] = {
    [G_POOL_PLAYER] = { g_player_types, 1, G_ACTOR_PLAYER, 1 },
    [G_POOL_PEDESTRIAN] = { g_walker_types, E_ARRAY_COUNT(g_walker_types), G_ACTOR_PEDESTRIAN,
                            G_PEDESTRIAN_COUNT },
    [G_POOL_POLICE] = { g_police_types,
                        DATA_POOL_POLICE_COUNT > 0 ? E_ARRAY_COUNT(g_police_types) : 0,
                        G_ACTOR_POLICE, DATA_POOL_POLICE_COUNT },
};

const e_actors_config g_actors_config = {
    .types = g_actor_types,
    .ntypes = E_ARRAY_COUNT(g_actor_types),
    .capacity = G_MAX_CHARACTERS,
    .oneshot = G_INTENT_NEXT_WEAPON,
    .pools = g_actor_pools,
    .npools = G_ACTOR_POOLS,
};

/* ------------------------------------------------------------------------- */
/* Cars                                                                      */
/* ------------------------------------------------------------------------- */

#if DATA_POOL_CAR_COUNT > 0

/* An object of the pool `car`, with its profile. */
#define G_VEHICLE_(PROFILE, field) DATA_VEHICLE_PROFILE_##PROFILE##_##field
#define G_CAR_TYPE(OBJECT, prefab_id, PROFILE)                               \
    {                                                                        \
        .prefab = (prefab_id),                                               \
        .half_w = G_VEHICLE_(PROFILE, HALF_W),                               \
        .half_l = G_VEHICLE_(PROFILE, HALF_L),                               \
        .height = G_VEHICLE_(PROFILE, HEIGHT),                               \
        .probe_half = G_VEHICLE_(PROFILE, PROBE_HALF),                       \
        .max_speed = G_VEHICLE_(PROFILE, MAX_SPEED),                         \
        .max_reverse = G_VEHICLE_(PROFILE, MAX_REVERSE),                     \
        .accel = G_VEHICLE_(PROFILE, ACCEL),                                 \
        .brake = G_VEHICLE_(PROFILE, BRAKE),                                 \
        .rev_accel = G_VEHICLE_(PROFILE, REV_ACCEL),                         \
        .roll = G_VEHICLE_(PROFILE, ROLL),                                   \
        .drag = G_VEHICLE_(PROFILE, DRAG),                                   \
        .steer_rate = G_VEHICLE_(PROFILE, STEER_RATE),                       \
        .yaw_per_mps = G_VEHICLE_(PROFILE, TURN_RADIUS),                     \
        .yaw_rate_max = G_VEHICLE_(PROFILE, YAW_RATE_MAX),                   \
        .bounce = G_VEHICLE_(PROFILE, BOUNCE),                               \
        .enter_dist = G_VEH_ENTER_DIST, .enter_dy = G_VEH_ENTER_DY,          \
        .exit_gap = G_VEH_EXIT_GAP, .door_ahead = G_VEH_DOOR_OFS,            \
        .crush_speed = G_VEHICLE_(PROFILE, CRUSH_SPEED),                     \
        .crush_kill_speed = G_VEHICLE_(PROFILE, CRUSH_KILL_SPEED),           \
        .crush_damage = G_VEHICLE_(PROFILE, CRUSH_DAMAGE),                   \
        .cam_dist = G_VEH_CAM_DIST + 2 * (G_VEHICLE_(PROFILE, HALF_L) -       \
                                          G_VEH_CAM_HALF_L),                 \
        .cam_height = G_VEH_CAM_HEIGHT + G_VEHICLE_(PROFILE, HEIGHT) -       \
                      G_VEH_CAM_CAR_HEIGHT,                                  \
    },

static const e_vehicle_type g_vehicle_types[] = {
    DATA_POOL_CAR(G_CAR_TYPE) DATA_POOL_POLICE_CAR(G_CAR_TYPE)
};

#define G_CAR_PICK(i) G_VEHICLE_CAR + (i),
static const uint8_t g_traffic_types[] = { DATA_POOL_CAR_PICKS(G_CAR_PICK) };

#define G_VEHICLE_POLICE (G_VEHICLE_CAR + DATA_POOL_CAR_COUNT)
#define G_POLICE_CAR_PICK(i) G_VEHICLE_POLICE + (i),
static const uint8_t g_police_cars[] = {
#if DATA_POOL_POLICE_CAR_COUNT > 0
    DATA_POOL_POLICE_CAR_PICKS(G_POLICE_CAR_PICK)
#else
    G_VEHICLE_CAR   /* never drawn */
#endif
};

static const e_type_pool g_vehicle_pools[G_VEHICLE_POOLS] = {
    [G_POOL_CAR] = { g_traffic_types, E_ARRAY_COUNT(g_traffic_types), G_VEHICLE_CAR,
                     DATA_POOL_CAR_COUNT },
    [G_POOL_POLICE_CAR] = { g_police_cars,
                            DATA_POOL_POLICE_CAR_COUNT > 0 ? E_ARRAY_COUNT(g_police_cars) : 0,
                            G_VEHICLE_POLICE, DATA_POOL_POLICE_CAR_COUNT },
};

const e_vehicles_config g_vehicles_config = {
    .types = g_vehicle_types,
    .ntypes = E_ARRAY_COUNT(g_vehicle_types),
    .capacity = G_MAX_VEHICLES,
    .pools = g_vehicle_pools,
    .npools = G_VEHICLE_POOLS,
};

#endif /* DATA_POOL_CAR_COUNT > 0: without, game.c does not start the vehicles */

/* ------------------------------------------------------------------------- */
/* AI and traffic                                                            */
/* ------------------------------------------------------------------------- */

const e_ai_config g_ai_config = {
    .walker_types = g_walker_types,
    .nwalker_types = E_ARRAY_COUNT(g_walker_types),
    .walkers = G_AI_PEDESTRIANS,
    .free_actors = G_AI_FREE_CHARS,
    .spawn_min_dist = G_AI_SPAWN_MIN_DIST,
    .spawn_max_dist = G_AI_SPAWN_MAX_DIST,
    .despawn_dist = G_AI_DESPAWN_DIST,
    .spawn_period = G_AI_SPAWN_PERIOD,
    .spawn_tries = G_AI_SPAWN_TRIES,
    .hidden_limit = G_AI_HIDDEN_LIMIT,
    .corpse_hidden_limit = G_AI_CORPSE_HIDDEN_LIMIT,
    .corpse_time = G_AI_CORPSE_TIME,
    .thinks_per_frame = G_AI_THINKS_PER_FRAME,
    .urgent_per_frame = G_AI_URGENT_PER_FRAME,
    .walk_move = G_AI_PED_WALK_MOVE,
    .ahead_cells = G_AI_PED_AHEAD,
    .search_cells = G_AI_PED_SEARCH,
    .pause_odds = G_AI_PED_PAUSE_ODDS,
    .turn_odds = G_AI_PED_TURN_ODDS,
    .cross_time = G_AI_CROSS_TIME,
    .flee_vehicle_dist = G_AI_FLEE_CAR_DIST,
    .dodge_time = G_AI_DODGE_TIME,
    .freeze_odds = G_AI_FREEZE_ODDS,
    .flee_player_dist = G_AI_FLEE_PLAYER_DIST,
    .flee_time = G_AI_FLEE_TIME,
    .alert_flee_time = G_AI_ALERT_FLEE_TIME,
    .death_alarm_radius = G_AI_DEATH_ALARM_RADIUS,
    .hit_alarm_radius = G_AI_CRASH_ALARM_RADIUS,
    .attack_range = g_weapon_reach,
    .attack_buttons = G_INTENT_FIRE,
    .seed = G_AI_SEED,
};

#if DATA_POOL_CAR_COUNT > 0
const e_traffic_config g_traffic_config = {
    .vehicle_types = g_traffic_types,
    .nvehicle_types = E_ARRAY_COUNT(g_traffic_types),
    .driver_types = g_walker_types,   /* pedestrians drive */
    .ndriver_types = E_ARRAY_COUNT(g_walker_types),
    .vehicles = G_AI_CARS,
    .free_vehicles = G_AI_FREE_VEHICLES,
    .cruise_speed = G_AI_CAR_CRUISE,
    .turn_speed = G_AI_CAR_TURN_SPEED,
    .uturn_speed = G_AI_CAR_UTURN_SPEED,
    .look = G_AI_CAR_LOOK,
    .gap = G_AI_CAR_GAP,
    .pass_room = G_AI_CAR_PASS_ROOM,
    .stop_back = G_AI_CAR_STOP_BACK,
    .walker_gap = G_AI_CAR_PED_GAP,
    .lane_search = G_AI_CAR_LANE_SEARCH,
};
#endif

/* ------------------------------------------------------------------------- */
/* Cameras                                                                   */
/* ------------------------------------------------------------------------- */

const e_follow_cam_config g_camera_config = {
    .distance = G_CAM_DIST,
    .elevations = { G_CAM_ELEV, E_ANGLE_DEG(35), E_ANGLE_DEG(55), E_ANGLE_DEG(75),
                    E_ANGLE_DEG(88) },
    .nelevations = 5,
    .min_dist = G_CAM_MIN_DIST,
    .wall_margin = G_CAM_WALL_MARGIN,
    .floor_gap = G_CAM_FLOOR_GAP,
    .clearance = E_FX_FRAC(3, 10),      /* from the sides of walls */
    .pull_step = E_FX_FRAC(1, 4),
    .look_up = G_CAM_LOOK_UP,
    .orbit_rate = G_CAM_ORBIT_RATE,
    .rate_focus = E_FX(10),             /* lag rates, 1/s */
    .rate_yaw = E_FX(4),
    .rate_elev = E_FX(2),
    .rate_dist = E_FX(3),
};

const e_fly_cam_config g_fly_config = { G_FLY_SPEED, G_FLY_TURN_RATE };
