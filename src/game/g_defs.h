/*
 * g_defs.h - the demo game's own definitions, given to the engine's gameplay
 * modules (e_play.h): its character and car types, its pool sizes, the settings
 * of the AI, the traffic and the cameras, and its own intent bits. Every tuning
 * value of the demo is a constant here; g_defs.c puts them into the structs.
 *
 * Units: e_fx 16.16 metres, m/s and seconds; e_angle with 65536 = one turn.
 */
#ifndef G_DEFS_H
#define G_DEFS_H

#include "e_engine.h"
#include "e_play.h"

/* ------------------------------------------------------------------------- */
/* Pools                                                                     */
/* ------------------------------------------------------------------------- */

/* Characters (the engine's actors) and cars (vehicles) at once. */
#define G_MAX_CHARACTERS  12
#define G_MAX_VEHICLES    8

/* ------------------------------------------------------------------------- */
/* Intent bits of the game (e_intent.buttons)                                */
/* ------------------------------------------------------------------------- */

#define G_INTENT_FIRE        E_INTENT_GAME(0) /* level: shoot the weapon in hand
                                                 while set (on foot) */
#define G_INTENT_NEXT_WEAPON E_INTENT_GAME(1) /* one-shot: switch to the next
                                                 weapon held */

/* ------------------------------------------------------------------------- */
/* Characters                                                                */
/* ------------------------------------------------------------------------- */

/* Character types (e_actor.type). They differ by their prefab only. */
enum {
    G_ACTOR_PLAYER = 0,      /* the protagonist, story characters (prefab
                                `player`) */
    G_ACTOR_PEDESTRIAN = 1,  /* the AI's walkers and drivers (`pedestrian`) */
    G_ACTOR_TYPE_COUNT = 2
};

/* Box: 0.5 m square footprint, 1.8 m tall (the player prefab's size). */
#define G_CHAR_HALF_W     E_FX_FRAC(1, 4)
#define G_CHAR_HEIGHT     E_FX_FRAC(9, 5)
/* Eye height above the feet: the follow camera's focus. */
#define G_CHAR_HEAD       E_FX_FRAC(8, 5)
/* Focus height above the floor once dead: the body lies flat, so the camera
 * looks down at it instead of at a head. */
#define G_CAM_DEAD_FOCUS  E_FX_FRAC(3, 5)
/* The player's box and eye height: every character's. */
#define G_PLAYER_HALF_W   G_CHAR_HALF_W
#define G_PLAYER_HEIGHT   G_CHAR_HEIGHT
#define G_PLAYER_HEAD     G_CHAR_HEAD

#define G_WALK_SPEED      E_FX(4)              /* m/s at move = 1 */
#define G_RUN_FACTOR      E_FX_FRAC(9, 5)      /* x1.8 with E_INTENT_RUN */
#define G_ACCEL           E_FX(24)             /* m/s^2 towards the wanted speed */
#define G_TURN_RATE       0x8000               /* angle units/s at turn = 1: 180 deg/s */
#define G_JUMP_SPEED      E_FX_FRAC(9, 2)      /* 4.5 m/s, a ~1 m high jump */

/* Limbed characters: the speeds above which they walk and run (else "idle"),
 * and the wrap of anim_time (a multiple of every looping animation's duration:
 * 0.5, 0.8 and 2 s). */
#define G_CHAR_ANIM_WALK  E_FX_FRAC(1, 5)      /* 0.2 m/s */
#define G_CHAR_ANIM_RUN   E_FX_FRAC(22, 5)     /* 4.4 m/s: above a walk */
#define G_CHAR_ANIM_WRAP  E_FX(64)

#define G_CHAR_MAX_HEALTH 100

/* Length of the corpse prefab (`corpse`: the red box lying flat, 0.5 x 0.35 x
 * 1.8 m, pivot at the feet end) along its heading, from the feet to the head. */
#define G_CHAR_CORPSE_LENGTH E_FX_FRAC(9, 5)

/* ------------------------------------------------------------------------- */
/* Cars                                                                      */
/* ------------------------------------------------------------------------- */

/* Vehicle types (e_vehicle.type). */
enum {
    G_VEHICLE_CAR = 0,       /* the `car` prefab */
    G_VEHICLE_TYPE_COUNT = 1
};

/* Size: the `car` prefab, about 1.8 x 1.4 x 4.2 m. */
#define G_VEH_HALF_W       E_FX_FRAC(9, 10)     /* 1.8 m wide */
#define G_VEH_HALF_L       E_FX_FRAC(21, 10)    /* 4.2 m long */
#define G_VEH_HEIGHT       E_FX_FRAC(7, 5)      /* 1.4 m tall */
#define G_VEH_PROBE_HALF   E_FX_FRAC(4, 5)      /* half-width of the probes on
                                                   its axis */

/*
 * Handling (the physics is described in e_vehicle.h). Measured on the host
 * (tests/test_vehicle.c): 0 -> 14 m/s in ~2.5 s, 14 -> 0 m/s in ~1.1 s and
 * ~8 m of braking. A 5 m turn radius up to ~7.9 m/s, then a radius that grows
 * with the speed (8.9 m at the top speed, about one road crossing); full lock
 * in 0.2 s.
 */
#define G_VEH_MAX_SPEED    E_FX(14)             /* m/s forward (50 km/h) */
#define G_VEH_MAX_REVERSE  E_FX(4)              /* m/s backward */
#define G_VEH_ACCEL        E_FX(7)              /* m/s^2, throttle */
#define G_VEH_BRAKE        E_FX(12)             /* m/s^2, brake */
#define G_VEH_REV_ACCEL    E_FX(5)              /* m/s^2, reverse */
#define G_VEH_ROLL         E_FX_FRAC(5, 2)      /* m/s^2, coasting */
#define G_VEH_DRAG         E_FX_FRAC(1, 50)     /* 1/m: drag = 0.02 v^2 */
#define G_VEH_STEER_RATE   E_FX(5)              /* steer units per second */
#define G_VEH_TURN_RADIUS  5                    /* metres, at low speed */
/* Yaw rate per m/s, in angle units per second: 65536 / (2 pi R). */
#define G_VEH_YAW_PER_MPS  (10430 / G_VEH_TURN_RADIUS)
#define G_VEH_YAW_RATE_MAX 0x4000               /* angle units/s: 90 deg/s */
#define G_VEH_BOUNCE       E_FX_FRAC(1, 4)      /* car against car */

/* A character on foot whose centre is within this distance of the car's
 * outline (any side), its feet within G_VEH_ENTER_DY of the car's floor, can
 * get in with USE. */
#define G_VEH_ENTER_DIST   E_FX_FRAC(3, 2)
#define G_VEH_ENTER_DY     E_FX_FRAC(3, 2)
/* Getting out: this far from the side of the car, this far ahead of its centre
 * (the driver's door). */
#define G_VEH_EXIT_GAP     E_FX_FRAC(1, 5)
#define G_VEH_DOOR_OFS     E_FX_FRAC(2, 5)

/* Running over (e_vehicle.h): the speed of impact that hurts and that kills,
 * and the damage between them (51 at 3 m/s, 85 at 5 m/s). */
#define G_VEH_CRUSH_SPEED      E_FX(3)          /* m/s of impact: hurts */
#define G_VEH_CRUSH_KILL_SPEED E_FX(6)          /* m/s of impact: kills */
#define G_VEH_CRUSH_DAMAGE     17               /* health per m/s of impact */

/* The follow camera while driving: 10 m behind a focus 3 m up (on foot: 4.5 m
 * and 1.6 m). At the 15 degree elevation the camera sits ~5.6 m above the road:
 * the whole car shows in the lower third of the screen, with ~16 m of road
 * ahead of it before the 26 m draw distance. */
#define G_VEH_CAM_DIST     E_FX(10)
#define G_VEH_CAM_HEIGHT   E_FX(3)

/* ------------------------------------------------------------------------- */
/* AI                                                                        */
/* ------------------------------------------------------------------------- */

/* Spawn only farther than this from the camera (and out of view). */
#define G_AI_SPAWN_MIN_DIST   E_FX(18)
/* ... and nearer than this (inside the draw distance). */
#define G_AI_SPAWN_MAX_DIST   (E_DRAW_DISTANCE - E_FX(2))
/* Despawn farther than this from the camera. */
#define G_AI_DESPAWN_DIST     (E_DRAW_DISTANCE + E_FX(8))
/* Brains that think per frame (round robin over the pools). At 24 fps and
 * 12 + 8 slots, 2 per frame is a decision every ~0.4 s per brain. */
#define G_AI_THINKS_PER_FRAME 2
/* Extra decisions per frame for brains that asked to think now. */
#define G_AI_URGENT_PER_FRAME 2

/* Spawner. With 12 characters the budgets give 6 pedestrians and 4 cars, or 8
 * pedestrians while no car could spawn yet. */
#define G_AI_PEDESTRIANS      8    /* wanted AI pedestrians (fewer with cars) */
#define G_AI_CARS             4    /* wanted AI cars */
#define G_AI_FREE_CHARS       1    /* character slots the spawner never takes */
#define G_AI_FREE_VEHICLES    1    /* car slots the spawner never takes */
#define G_AI_SPAWN_PERIOD     4    /* frames between two spawner runs */
#define G_AI_SPAWN_TRIES      6    /* random places tried per spawn */
#define G_AI_HIDDEN_LIMIT     120  /* runs out of view before a despawn
                                      (~20 s at 24 fps) */
#define G_AI_SEED             0x2545F491u

/* Pedestrians. */
#define G_AI_PED_WALK_MOVE    E_FX_FRAC(1, 2)   /* 2 m/s */
#define G_AI_PED_AHEAD        3                 /* cells of look-ahead */
#define G_AI_PED_SEARCH       4                 /* cells searched to get back */
#define G_AI_PED_PAUSE_ODDS   40                /* 1 decision in 40 pauses */
#define G_AI_PED_TURN_ODDS    8                 /* 1 in 8 turns at a branch */
#define G_AI_CROSS_TIME       E_FX(8)           /* s waited at a crossing */
#define G_AI_FLEE_CAR_DIST    E_FX(9)           /* the player's car on the pavement */
#define G_AI_DODGE_TIME       E_FX_FRAC(9, 10)  /* s before a car would hit */
#define G_AI_FREEZE_ODDS      3                 /* 1 in 3 is too scared to move */
#define G_AI_FLEE_PLAYER_DIST 0                 /* the player on foot: no fear */
#define G_AI_FLEE_TIME        E_FX(3)

/* Death and alerts (shots alarm with G_WPN_ALARM_RADIUS, g_weapon.h). */
#define G_AI_ALERT_FLEE_TIME     E_FX(5)       /* s of flight after an alert */
#define G_AI_DEATH_ALARM_RADIUS  E_FX(12)      /* m around a death */
#define G_AI_CRASH_ALARM_RADIUS  E_FX(10)      /* m around a pedestrian hit by a car */
#define G_AI_CORPSE_TIME         E_FX(20)      /* s before a corpse is removed */
#define G_AI_CORPSE_HIDDEN_LIMIT 24            /* spawner runs hidden (~4 s at
                                                  24 fps) before a corpse goes */

/* Drivers. */
#define G_AI_CAR_CRUISE       E_FX(8)           /* m/s, ~29 km/h */
#define G_AI_CAR_TURN_SPEED   E_FX(4)
#define G_AI_CAR_UTURN_SPEED  E_FX_FRAC(5, 2)
#define G_AI_CAR_LOOK         E_FX(4)           /* look-ahead at rest */
#define G_AI_CAR_GAP          E_FX(2)           /* bumper gap kept when stopped */
#define G_AI_CAR_PASS_ROOM    E_FX(3)           /* more behind what is parked */
#define G_AI_CAR_STOP_BACK    E_FX_FRAC(5, 2)   /* from the junction, waiting */
#define G_AI_CAR_PED_GAP      E_FX_FRAC(3, 2)
#define G_AI_CAR_LANE_SEARCH  E_FX(8)           /* e_road_nearest_lane radius */

/* ------------------------------------------------------------------------- */
/* Cameras                                                                   */
/* ------------------------------------------------------------------------- */

/* Follow camera (on foot; G_VEH_CAM_* while driving). A scene may set its own
 * distance (camera_dist). */
#define G_CAM_DIST        E_FX_FRAC(9, 2)      /* 4.5 m from the head */
#define G_CAM_ELEV        E_ANGLE_DEG(15)      /* above the head, seen from it */
#define G_CAM_MIN_DIST    E_FX(1)              /* never closer to the head */
#define G_CAM_WALL_MARGIN (E_NEAR + E_FX_FRAC(1, 10)) /* gap kept before a hit */
#define G_CAM_FLOOR_GAP   E_FX_FRAC(3, 10)     /* above the floor under it */
#define G_CAM_ORBIT_RATE  0x5555               /* L/R orbit: 120 deg/s */
#define G_CAM_LOOK_UP     E_FX_FRAC(1, 4)      /* look this far above the head */

/* Debug free camera. */
#define G_FLY_SPEED       E_FX(8)
#define G_FLY_TURN_RATE   0x4000               /* 90 deg/s */

/* ------------------------------------------------------------------------- */
/* The structs the engine reads (g_defs.c)                                   */
/* ------------------------------------------------------------------------- */

extern const e_actors_config     g_actors_config;
extern const e_vehicles_config   g_vehicles_config;
extern const e_ai_config         g_ai_config;
extern const e_traffic_config    g_traffic_config;
extern const e_follow_cam_config g_camera_config;
extern const e_fly_cam_config    g_fly_config;

#endif /* G_DEFS_H */
