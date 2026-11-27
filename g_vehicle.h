/*
 * g_vehicle.h - cars (contract written by task T11, implemented by T13).
 * The physics model, its constants and the collision approach are below
 * ("Physics") and at the top of g_vehicle.c.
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
 * Status (T13): implemented. Cars are drawn with the `car` prefab of assets
 * version 3 (DATA_PREFAB_CAR, task T12). The game itself spawns no car: the
 * traffic comes from the spawner (g_ai, T14).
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
/* T13: 10 m behind and a focus 3 m up (on foot: 4.5 m and 1.6 m). At the
 * 15 degree elevation the camera sits ~5.6 m above the road: the whole car
 * shows in the lower third of the screen, with ~16 m of road ahead of it
 * before the 26 m draw distance (tuned on frames of the city). */
#define G_VEH_CAM_DIST    E_FX(10)
#define G_VEH_CAM_HEIGHT  E_FX(3)

/* ------------------------------------------------------------------------- */
/* Physics (T13; g_vehicle.c has the details of one step)                    */
/* ------------------------------------------------------------------------- */

/*
 * An arcade bicycle model: the car always moves along its heading (no
 * sideways slip), and turns at a yaw rate proportional to its signed speed.
 *
 * Speed, in m/s along the heading, from intent.move on the ground:
 *   move > 0   throttle: accelerate at G_VEH_ACCEL up to move * G_VEH_MAX_SPEED
 *              (an AI may ask for a fraction of the top speed); brake first
 *              while rolling backwards;
 *   move < 0   brake at |move| * G_VEH_BRAKE while rolling forwards, then
 *              reverse at G_VEH_REV_ACCEL down to |move| * G_VEH_MAX_REVERSE;
 *   move = 0   coast: G_VEH_ROLL towards 0;
 *   always     drag: G_VEH_DRAG * speed^2 (it shapes the acceleration curve;
 *              the throttle still reaches the exact top speed).
 * In the air only the drag acts. Measured on the host (tests/test_vehicle.c):
 * 0 -> 14 m/s in ~2.5 s, 14 -> 0 m/s in ~1.1 s and ~8 m of braking.
 *
 * Steering: `steer` eases linearly towards intent.turn at G_VEH_STEER_RATE
 * (full lock in 0.2 s). Yaw rate = steer * min(|speed| / G_VEH_TURN_RADIUS,
 * G_VEH_YAW_RATE_MAX), with the sign of the speed: no turning in place, a 5 m
 * radius up to ~7.9 m/s, then a radius that grows with the speed (8.9 m at
 * the top speed, about one road crossing).
 *
 * Height: like e_world_move_box. The car steps up onto floors up to
 * E_STEP_MAX above its own (kerbs, ramps), sticks to floors up to E_STEP_MAX
 * below (down a ramp), falls otherwise (gravity E_GRAVITY), and does not
 * pitch or roll: it sits on the highest floor under it.
 *
 * Collisions (no damage to the car):
 *   - grid: 7 probes (3 boxes on its axis, 4 corners) through
 *     e_world_floor_under, sub-steps of at most G_VEH_SUBSTEP, flush stop and
 *     slide per axis, the speed keeps its projection on the free axis;
 *   - living characters on foot: pushed sideways out of the car's outline,
 *     and run over when hit hard enough (see "Crushing" below); corpses are
 *     flat: never pushed, the car drives over them;
 *   - other cars: three circles of radius G_VEH_HALF_W each; the car is
 *     pushed out and bounces back at G_VEH_BOUNCE of its speed.
 * dt is clamped to G_VEH_DT_MAX: no tunnelling at the top speed.
 */
#define G_VEH_MAX_SPEED    E_FX(14)            /* m/s forward (50 km/h) */
#define G_VEH_MAX_REVERSE  E_FX(4)             /* m/s backward */
#define G_VEH_ACCEL        E_FX(7)             /* m/s^2, throttle */
#define G_VEH_BRAKE        E_FX(12)            /* m/s^2, brake */
#define G_VEH_REV_ACCEL    E_FX(5)             /* m/s^2, reverse */
#define G_VEH_ROLL         E_FX_FRAC(5, 2)     /* m/s^2, coasting */
#define G_VEH_DRAG         E_FX_FRAC(1, 50)    /* 1/m: drag = 0.02 v^2 */
#define G_VEH_STEER_RATE   E_FX(5)             /* steer units per second */
#define G_VEH_TURN_RADIUS  5                   /* metres, at low speed */
/* Yaw rate per m/s, in angle units per second: 65536 / (2 pi R). */
#define G_VEH_YAW_PER_MPS  (10430 / G_VEH_TURN_RADIUS)
#define G_VEH_YAW_RATE_MAX 0x4000              /* angle units/s: 90 deg/s */
#define G_VEH_BOUNCE       E_FX_FRAC(1, 4)     /* car against car */
#define G_VEH_SUBSTEP      E_FX_FRAC(1, 2)     /* metres per grid sub-step */
#define G_VEH_DT_MAX       E_FX_FRAC(1, 10)    /* seconds */

/*
 * Crushing (M6, task T16). A living character on foot that the car's front
 * (driving forwards) or back (reversing) runs into this step is hit: it was
 * beyond that end of the outline (plus G_CHAR_HALF_W), and within its width,
 * as seen from the car's pose before the step, and is inside the outline
 * after it. A character the car's side sweeps over, or one already inside
 * (being pushed), is never hit: the car has no sideways velocity.
 *   impact = |car speed| - (the character's own speed away from the car,
 *            if any; walking into the car adds nothing)
 *   impact < G_VEH_CRUSH_SPEED       pushed aside only, as before;
 *   impact >= G_VEH_CRUSH_KILL_SPEED killed at once (g_character_kill);
 *   in between                        g_character_damage of
 *                                     impact * G_VEH_CRUSH_DAMAGE health
 *                                     (51 at 3 m/s, 85 at 5 m/s), then
 *                                     pushed aside; pedestrians within
 *                                     G_AI_CRASH_ALARM_RADIUS flee (a death
 *                                     alarms them through g_character_kill).
 * The attacker is the car's driver, or -1 without one. The car's own driver
 * is in the car (G_CHAR_IN_VEHICLE), so it is never hit, nor a character
 * that got in this frame (game.c runs g_vehicle_try_enter before the cars
 * move); a dead character cannot get in. The car does not slow down.
 * Cost: one more frame transform per character inside the outline.
 */
#define G_VEH_CRUSH_SPEED      E_FX(3)         /* m/s of impact: hurts */
#define G_VEH_CRUSH_KILL_SPEED E_FX(6)         /* m/s of impact: kills */
#define G_VEH_CRUSH_DAMAGE     17              /* health per m/s of impact */

/* ------------------------------------------------------------------------- */
/* Vehicle                                                                   */
/* ------------------------------------------------------------------------- */

/* g_vehicle.flags. Bits 0x10..0x80 are free for T14 (additive). */
#define G_VEH_ACTIVE      0x01u  /* the slot is in use */
#define G_VEH_PERSISTENT  0x02u  /* never despawned by the spawner (a story
                                    car, the car the player last drove) */
#define G_VEH_LAST_DRIVEN 0x04u  /* T13: the car the player got into last.
                                    g_vehicle_try_enter sets it together with
                                    G_VEH_PERSISTENT (when the car was not
                                    persistent already), and clears both from
                                    the previous such car */
#define G_VEH_CONTACT     0x08u  /* T13, internal to g_vehicle.c: the car
                                    touched a wall in its last step */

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
 * G_VEH_ACTIVE. Returns the index, or -1 when the pool is full. The floor is
 * the highest one under the car that is at most E_STEP_MAX above the ground
 * at its centre (a car spawned against a wall is not put on top of it); the
 * caller picks a clear spot (a car that overlaps a wall can drive out of it
 * but not further in).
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
 * G_VEH_ENTER_DIST (and within 1.5 m of its height); a dead one never
 * does (T16). A car driven by an AI
 * (not the player) has its driver thrown out first, GTA style, as
 * g_vehicle_exit: it goes back to its default_ctrl with a zero intent (its
 * brain is left to g_ai); a car the player drives is never taken. On
 * success the character gets G_CHAR_IN_VEHICLE and `vehicle`, the car gets
 * `driver`, and the index of the car is returned; -1 otherwise (no car near,
 * or the character is already in one). The character keeps its controller.
 */
int g_vehicle_try_enter(e_engine *e, int ch_index);

/*
 * The driver of car `v_index` gets out: put on the floor next to the
 * driver's door (left side), or on the other side or behind when that is in
 * a wall or on another car, facing the car's heading (the car's centre when
 * every spot is blocked); G_CHAR_IN_VEHICLE cleared, vehicle = -1,
 * the car's driver = -1. Does nothing without a driver or on an invalid slot.
 */
void g_vehicle_exit(e_engine *e, int v_index);

/* Queues every active car for e_render (e_draw_prefab, one dynamic object
 * each). */
void g_vehicle_draw(e_engine *e);

#endif /* G_VEHICLE_H */
