/*
 * g_vehicle.h - cars (contract written by task T11, implemented by T13).
 *
 * Units as in g_character.h: e_fx metres, m/s and seconds; e_angle with
 * 65536 = one turn, 0 = north (-Z), counter-clockwise.
 *
 * A car is driven by the same g_intent as a character on foot (see the table
 * in g_character.h): move is throttle (+) or brake then reverse (-), turn is
 * the steering (+ = left), and USE leaves the car. The intent comes from the
 * driver character: game.c passes `&driver->intent` to g_vehicle_step, so the
 * player's input and the AI drivers (g_ai) go through one code path. A car
 * without a driver gets a zero intent (it rolls to a stop).
 *
 * ---------------------------------------------------------------------------
 * Ownership
 * ---------------------------------------------------------------------------
 *   - The pool of G_MAX_VEHICLES cars is a static array in g_vehicle.c (no
 *     heap). Cars are addressed by index (0 .. G_MAX_VEHICLES - 1), valid
 *     until g_vehicle_remove; store indices, not pointers, across frames.
 *   - g_vehicle.c owns every field of g_vehicle except `brain`, and the
 *     character fields G_CHAR_IN_VEHICLE and `vehicle` (entering and leaving,
 *     both sides are updated together: v->driver == i exactly when
 *     characters[i] has G_CHAR_IN_VEHICLE and vehicle == v's index).
 *   - g_ai.c owns `brain` (the lane following of an AI driver), spawns and
 *     despawns traffic with g_vehicle_spawn / g_vehicle_remove, and writes the
 *     intent of AI drivers.
 *   - game.c calls, every frame (see the frame order in game.h):
 *       g_vehicle_try_enter  when a character on foot has USE in its intent;
 *       g_vehicle_step       for every active car;
 *       g_vehicle_draw       once.
 *     While the player drives, game.c's follow camera orbits the car with the
 *     G_VEH_CAM_* values below instead of the on-foot ones.
 *
 * Status (T11): g_vehicle.c is a stub. It keeps the pool, but
 * g_vehicle_spawn returns -1, so there are no cars and every other call does
 * nothing. T13 fills it in without changing game.c.
 */
#ifndef G_VEHICLE_H
#define G_VEHICLE_H

#include "e_engine.h"
#include "g_character.h"

#define G_MAX_VEHICLES    8

/* ------------------------------------------------------------------------- */
/* Car size (the `car` prefab of T12: about 1.8 x 1.4 x 4.2 m)               */
/* ------------------------------------------------------------------------- */

#define G_VEH_HALF_W      E_FX_FRAC(9, 10)     /* 1.8 m wide */
#define G_VEH_HALF_L      E_FX_FRAC(21, 10)    /* 4.2 m long */
#define G_VEH_HEIGHT      E_FX_FRAC(7, 5)      /* 1.4 m tall */

/* A character on foot whose centre is within this distance of the car's
 * outline (its box, any side) can get in with USE. */
#define G_VEH_ENTER_DIST  E_FX_FRAC(3, 2)

/* ------------------------------------------------------------------------- */
/* Driving camera (read by game.c while the player is G_CHAR_IN_VEHICLE)     */
/* ------------------------------------------------------------------------- */

/* The follow camera orbits a focus G_VEH_CAM_HEIGHT above the car's floor
 * point (body.y), G_VEH_CAM_DIST away, behind the car's heading, with the
 * same elevation, lag and wall handling as on foot. T13 may tune the values;
 * game.c only uses the names. */
#define G_VEH_CAM_DIST    E_FX(7)
#define G_VEH_CAM_HEIGHT  E_FX_FRAC(3, 2)

/* ------------------------------------------------------------------------- */
/* Vehicle                                                                   */
/* ------------------------------------------------------------------------- */

/* g_vehicle.flags. Bits 0x04..0x80 are free for T13 / T14 (additive). */
#define G_VEH_ACTIVE      0x01u  /* the slot is in use */
#define G_VEH_PERSISTENT  0x02u  /* never despawned by the spawner (a story
                                    car, the car the player last drove) */

/* No lane (g_drive_brain.lane). */
#define G_LANE_NONE       0xFFFFu

/*
 * The lane-following state of an AI driver: owned by g_ai.c, zeroed by
 * g_vehicle_spawn except lane = next_lane = G_LANE_NONE. Lane ids are the lane
 * indices of the road graph that T12 adds (src/e_roads.h, in flash).
 */
typedef struct g_drive_brain {
    uint16_t lane;          /* the lane the car follows, or G_LANE_NONE */
    uint16_t next_lane;     /* the lane chosen at the end node, or G_LANE_NONE */
    e_fx     along;         /* metres from the start of `lane` */
    uint16_t timer;         /* a countdown, units chosen by g_ai */
    uint8_t  mode;          /* g_ai's state, 0 = just spawned */
    uint8_t  arg;           /* a free byte for the current mode */
} g_drive_brain;

typedef struct g_vehicle {
    e_body   body;          /* (x, z) the centre of the car, y its floor (the
                               prefab pivot); vy and on_ground for falls;
                               half_w = G_VEH_HALF_W, height = G_VEH_HEIGHT.
                               The length (G_VEH_HALF_L) is g_vehicle.c's
                               business */
    e_angle  heading;       /* facing, 0 = north, CCW */
    uint16_t prefab;        /* index into e_game_data.prefabs */
    e_fx     speed;         /* signed m/s along the heading (+ = forward) */
    e_fx     steer;         /* current steering in [-1, 1] (+ = left), eased
                               towards intent.turn */
    uint8_t  flags;         /* G_VEH_* */
    int8_t   driver;        /* index of the character driving it, or -1 */
    uint8_t  pad[2];
    g_drive_brain brain;    /* g_ai's private state */
} g_vehicle;

/* ------------------------------------------------------------------------- */
/* Pool                                                                      */
/* ------------------------------------------------------------------------- */

/* Empties the pool (g_init). */
void g_vehicles_reset(void);

/*
 * Takes a free slot and puts an empty car on the floor at (x, z) (its centre)
 * facing `heading`, stopped, with the car prefab. `flags` adds to
 * G_VEH_ACTIVE. Returns the index, or -1 when the pool is full (the T11 stub
 * always returns -1).
 */
int g_vehicle_spawn(e_engine *e, e_fx x, e_fx z, e_angle heading, uint8_t flags);

/*
 * Frees car `index`. Its driver, if any, is removed too when the spawner may
 * despawn it (g_character_can_despawn); otherwise (the player, a persistent
 * character) the driver is put out next to the car first, as g_vehicle_exit.
 * Returns 1 when removed, 0 on an invalid or free slot.
 */
int g_vehicle_remove(e_engine *e, int index);

/* The slot `index` (active or not), or NULL when out of range. */
g_vehicle *g_vehicle_get(int index);

/* Number of active cars. */
int g_vehicle_count(void);

/* ------------------------------------------------------------------------- */
/* Driving                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * Moves an active car by dt seconds with intent `in` (its driver's intent, or
 * a zero intent without a driver; see the table in g_character.h): arcade
 * bicycle model, grid collisions through the public e_world queries, circle
 * tests against characters and other cars. With USE the driver leaves the car
 * (g_vehicle_exit) and the car rolls on without a driver. While it has a
 * driver, it keeps the driver's body at the car (x, z of the centre, y of the
 * floor), the driver's heading equal to the car's and the driver's speed at
 * 0, so the character is where its car is for the spawner and the camera.
 */
void g_vehicle_step(e_engine *e, g_vehicle *v, const g_intent *in, e_fx dt);

/*
 * Character `ch_index`, on foot, tries to get into the nearest car within
 * G_VEH_ENTER_DIST. A car driven by an AI (not the player) has its driver
 * thrown out first, GTA style; a car the player drives is never taken. On
 * success the character gets G_CHAR_IN_VEHICLE and `vehicle`, the car gets
 * `driver`, and the index of the car is returned; -1 otherwise (no car near,
 * or the character is already in one). The character keeps its controller.
 */
int g_vehicle_try_enter(e_engine *e, int ch_index);

/*
 * The driver of car `v_index` gets out: put on the floor next to the
 * driver's door (left side), or on the other side or behind when that is in
 * a wall, facing the car's heading; G_CHAR_IN_VEHICLE cleared, vehicle = -1,
 * the car's driver = -1. Does nothing without a driver or on an invalid slot.
 */
void g_vehicle_exit(e_engine *e, int v_index);

/* Queues every active car for e_render (e_draw_prefab, one dynamic object
 * each). */
void g_vehicle_draw(e_engine *e);

#endif /* G_VEHICLE_H */
