/*
 * g_defs.c - the demo's types and settings for the engine's gameplay modules,
 * from the constants of g_defs.h and the generated data (data.h).
 */
#include "g_defs.h"
#include "data.h"

/* Ground values of e_cell.ground: the compiler emits them in data.h; 0 and 1
 * are the places of the road and the pavement in the city's terrain materials,
 * kept as a fallback for data without them. */
#ifndef DATA_GROUND_SIDEWALK
#define DATA_GROUND_SIDEWALK 1
#endif
#ifndef DATA_GROUND_ROAD
#define DATA_GROUND_ROAD 0
#endif

/* The objects are the ones the project gives to the roles of classes.json. The
 * pedestrians look like the player without one of their own. */
#define G_PEDESTRIAN_PREFAB                                                  \
    (DATA_OBJECT_PEDESTRIAN != E_NO_PREFAB ? DATA_OBJECT_PEDESTRIAN : DATA_OBJECT_PLAYER)

/* ------------------------------------------------------------------------- */
/* Characters                                                                */
/* ------------------------------------------------------------------------- */

/* Both types: the same body and moves, another prefab. */
#define G_CHARACTER_TYPE(prefab_id)                                          \
    {                                                                        \
        .prefab = (prefab_id), .corpse_prefab = DATA_OBJECT_CORPSE,          \
        .half_w = G_CHAR_HALF_W, .height = G_CHAR_HEIGHT,                    \
        .head = G_CHAR_HEAD, .dead_head = G_CAM_DEAD_FOCUS,                  \
        .corpse_length = G_CHAR_CORPSE_LENGTH,                               \
        .walk_speed = G_WALK_SPEED, .run_factor = G_RUN_FACTOR,              \
        .accel = G_ACCEL, .jump_speed = G_JUMP_SPEED,                        \
        .turn_rate = G_TURN_RATE,                                            \
        .anim_idle = "idle", .anim_walk = "walk", .anim_run = "run",         \
        .anim_walk_speed = G_CHAR_ANIM_WALK,                                 \
        .anim_run_speed = G_CHAR_ANIM_RUN, .anim_wrap = G_CHAR_ANIM_WRAP,    \
        .max_health = G_CHAR_MAX_HEALTH                                      \
    }

static const e_actor_type g_actor_types[G_ACTOR_TYPE_COUNT] = {
    [G_ACTOR_PLAYER] = G_CHARACTER_TYPE(DATA_OBJECT_PLAYER),
    [G_ACTOR_PEDESTRIAN] = G_CHARACTER_TYPE(G_PEDESTRIAN_PREFAB),
};

const e_actors_config g_actors_config = {
    .types = g_actor_types,
    .ntypes = G_ACTOR_TYPE_COUNT,
    .capacity = G_MAX_CHARACTERS,
    .oneshot = G_INTENT_NEXT_WEAPON,
};

/* ------------------------------------------------------------------------- */
/* Cars                                                                      */
/* ------------------------------------------------------------------------- */

static const e_vehicle_type g_vehicle_types[G_VEHICLE_TYPE_COUNT] = {
    [G_VEHICLE_CAR] = {
        .prefab = DATA_OBJECT_CAR,
        .half_w = G_VEH_HALF_W, .half_l = G_VEH_HALF_L, .height = G_VEH_HEIGHT,
        .probe_half = G_VEH_PROBE_HALF,
        .max_speed = G_VEH_MAX_SPEED, .max_reverse = G_VEH_MAX_REVERSE,
        .accel = G_VEH_ACCEL, .brake = G_VEH_BRAKE, .rev_accel = G_VEH_REV_ACCEL,
        .roll = G_VEH_ROLL, .drag = G_VEH_DRAG,
        .steer_rate = G_VEH_STEER_RATE, .yaw_per_mps = G_VEH_YAW_PER_MPS,
        .yaw_rate_max = G_VEH_YAW_RATE_MAX, .bounce = G_VEH_BOUNCE,
        .enter_dist = G_VEH_ENTER_DIST, .enter_dy = G_VEH_ENTER_DY,
        .exit_gap = G_VEH_EXIT_GAP, .door_ahead = G_VEH_DOOR_OFS,
        .crush_speed = G_VEH_CRUSH_SPEED,
        .crush_kill_speed = G_VEH_CRUSH_KILL_SPEED,
        .crush_damage = G_VEH_CRUSH_DAMAGE,
        .cam_dist = G_VEH_CAM_DIST, .cam_height = G_VEH_CAM_HEIGHT,
    },
};

const e_vehicles_config g_vehicles_config = {
    .types = g_vehicle_types,
    .ntypes = G_VEHICLE_TYPE_COUNT,
    .capacity = G_MAX_VEHICLES,
};

/* ------------------------------------------------------------------------- */
/* AI and traffic                                                            */
/* ------------------------------------------------------------------------- */

static const uint8_t g_walker_types[] = { G_ACTOR_PEDESTRIAN };
static const uint8_t g_traffic_types[] = { G_VEHICLE_CAR };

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
    .seed = G_AI_SEED,
};

const e_traffic_config g_traffic_config = {
    .vehicle_types = g_traffic_types,
    .nvehicle_types = E_ARRAY_COUNT(g_traffic_types),
    .driver_types = g_walker_types,   /* pedestrians drive */
    .ndriver_types = E_ARRAY_COUNT(g_walker_types),
    /* No traffic without a car. */
    .vehicles = DATA_OBJECT_CAR != E_NO_PREFAB ? G_AI_CARS : 0,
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
