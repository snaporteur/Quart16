/*
 * e_vehicle.h - vehicles: their types, pool, arcade physics, collisions with the
 * world, with actors and with each other, entering, leaving and stealing, and
 * their drawing.
 *
 * Units as in e_actor.h: e_fx metres, m/s and seconds; e_angle with 65536 = one
 * turn, 0 = north (-Z), counter-clockwise.
 *
 * A vehicle is driven by the same e_intent as an actor on foot (e_actor.h):
 * move is throttle (+) or brake then reverse (-), turn is the steering (+ =
 * left), and E_INTENT_USE leaves it. The intent is the driver's
 * (e_play_update passes it), so a player and the AI drive through one code
 * path. Without a driver a vehicle gets a zero intent and rolls to a stop.
 *
 * ---------------------------------------------------------------------------
 * Ownership
 * ---------------------------------------------------------------------------
 *   - The pool is allocated from the persistent arena of the engine heap by
 *     e_vehicles_init, with the capacity the game chooses. Vehicles are
 *     addressed by index (0 .. capacity - 1), valid until e_vehicle_remove or
 *     e_vehicles_reset; store indices, not pointers, across frames. A game keeps
 *     its own per-vehicle data in arrays indexed by slot (see the events of
 *     e_play.h).
 *   - This module writes every field of e_vehicle except `brain`, and the
 *     actor fields E_ACTOR_IN_VEHICLE and `vehicle` (both sides change
 *     together: v->driver == i exactly when actor i has E_ACTOR_IN_VEHICLE and
 *     vehicle == v's index).
 *   - The AI (e_ai.h, traffic) owns `brain` and writes the intent of its
 *     drivers.
 *
 * ---------------------------------------------------------------------------
 * Physics (e_vehicle_step)
 * ---------------------------------------------------------------------------
 * An arcade bicycle model: the vehicle always moves along its heading (no
 * sideways slip) and turns at a yaw rate proportional to its signed speed. The
 * names below are the fields of e_vehicle_type.
 *
 * Speed, m/s along the heading, from intent.move, on the ground:
 *   move > 0   throttle: accelerate at accel up to move * max_speed (a driver
 *              may ask for a fraction of the top speed); brake first while
 *              rolling backwards;
 *   move < 0   brake at |move| * brake while rolling forwards, then reverse at
 *              rev_accel down to |move| * max_reverse;
 *   move = 0   coast: roll towards 0;
 *   always     drag: drag * speed^2 (it shapes the acceleration curve; the
 *              throttle still reaches the exact top speed).
 * In the air only the drag acts.
 *
 * Steering: `steer` eases linearly towards intent.turn at steer_rate. Yaw rate
 * = steer * clamp(speed * yaw_per_mps, +-yaw_rate_max): no turning in place, a
 * constant radius at low speed (yaw_per_mps = 65536 / (2 pi radius)), then a
 * radius that grows with the speed.
 *
 * Height: like e_world_move_box. The vehicle steps up onto floors up to
 * E_STEP_MAX above its own (kerbs, ramps), sticks to floors up to E_STEP_MAX
 * below (down a ramp), falls otherwise (E_GRAVITY), and does not pitch or roll:
 * it sits on the highest floor under it.
 *
 * Collisions (no damage to the vehicle):
 *   - world: the vehicle, a rectangle that turns, is probed with 7 square
 *     footprints in its own frame (e_world_floor_under): 3 of half-width
 *     probe_half on its axis, at 0 and +-(half_l - probe_half), and 4 tiny ones
 *     at its corners; a vehicle longer than 3 * probe_half has 2 more on its axis,
 *     halfway. A probe is blocked when its floor is more than E_STEP_MAX
 *     above the vehicle; a pose is allowed when it blocks no probe that was not
 *     already blocked, so a vehicle that starts in a wall can still drive out.
 *     The motion is split into 1, 2, 4 or 8 equal sub-steps of at most
 *     E_VEHICLE_SUBSTEP; in each, the heading turns (unless that is blocked),
 *     then X and Z move; a blocked axis is bisected (flush to a few cm) and
 *     stops for the rest of the step. After a contact on one axis the speed
 *     keeps its projection on the other, speed *= f^2 (f = the free component of
 *     the heading), on the first frame of the contact, and is capped at
 *     max_speed * f^2 while it lasts: a head-on hit stops the vehicle, a grazing
 *     one slides along the wall, at any frame rate;
 *   - living actors on foot: pushed sideways out of the outline, and run over
 *     when hit hard enough (below); corpses are flat: never pushed, driven over;
 *   - other vehicles: three circles of radius half_w each along the axis (five for
 *     a vehicle longer than 3 * half_w); this
 *     one is pushed out and bounces back at `bounce` of its speed.
 * dt is clamped to E_VEHICLE_DT_MAX: no tunnelling.
 * Cost: 7 e_world_floor_under per probe, up to ~6 probes per sub-step.
 *
 * ---------------------------------------------------------------------------
 * Running actors over
 * ---------------------------------------------------------------------------
 * A living actor on foot that the vehicle's front (driving forwards) or back
 * (reversing) runs into during a step is hit: it was beyond that end of the
 * outline (plus its half-width), and within its width, as seen from the pose
 * before the step, and is inside the outline after it. An actor the side sweeps
 * over, or one already inside (being pushed), is never hit: a vehicle has no
 * sideways velocity.
 *   impact = |vehicle speed| - (the actor's own speed away from it, if any;
 *            walking into the vehicle adds nothing)
 *   impact < crush_speed          pushed aside only;
 *   impact >= crush_kill_speed    killed at once (e_actor_kill);
 *   in between                    e_actor_damage of impact * crush_damage
 *                                 health, then pushed aside.
 * The attacker is the driver, or -1 without one. A hit sends
 * E_PLAY_VEHICLE_HIT (the AI's pedestrians flee from the survivors). The
 * driver is in the vehicle, so it is never hit, nor is an actor that got in
 * this frame (e_play_update lets actors get in before the vehicles move). The
 * vehicle does not slow down.
 */
#ifndef E_VEHICLE_H
#define E_VEHICLE_H

#include "e_engine.h"
#include "e_actor.h"

/* ------------------------------------------------------------------------- */
/* Types                                                                     */
/* ------------------------------------------------------------------------- */

/*
 * A kind of vehicle: a const struct of the game's, in a table the module reads
 * in place. e_vehicles_init refuses a type that breaks one of the limits noted
 * below.
 */
typedef struct e_vehicle_type {
    uint16_t prefab;         /* index into e_game_data.prefabs, its pivot at the
                                centre on the floor, front towards -Z */

    /* Outline: a box around the pivot. */
    e_fx     half_w;         /* half the width, > 0 */
    e_fx     half_l;         /* half the length, >= half_w and
                                <= 5 * probe_half (the probes span the
                                length) */
    e_fx     height;         /* > 0 */
    e_fx     probe_half;     /* half-width of the probes on the axis,
                                E_VEHICLE_CORNER_HALF < it <= half_w */

    /* Speed. */
    e_fx     max_speed;      /* m/s forwards, > 0; max_speed and max_reverse
                                * E_VEHICLE_DT_MAX <= E_VEHICLE_MAX_SUBSTEPS *
                                E_VEHICLE_SUBSTEP (40 m/s) */
    e_fx     max_reverse;    /* m/s backwards, > 0 */
    e_fx     accel;          /* m/s^2, throttle */
    e_fx     brake;          /* m/s^2, brake */
    e_fx     rev_accel;      /* m/s^2, reverse */
    e_fx     roll;           /* m/s^2, coasting */
    e_fx     drag;           /* 1/m: drag = drag * v^2 */

    /* Steering. */
    e_fx     steer_rate;     /* steer units per second */
    int32_t  yaw_per_mps;    /* angle units per second per m/s of speed:
                                65536 / (2 pi R) for a turn radius R */
    int32_t  yaw_rate_max;   /* angle units per second */

    e_fx     bounce;         /* share of the speed bounced back off another
                                vehicle */

    /* Getting in and out. */
    e_fx     enter_dist;     /* an actor within this of the outline can get
                                in */
    e_fx     enter_dy;       /* ... with its feet within this height of the
                                floor of the vehicle */
    e_fx     exit_gap;       /* gap between the outline and an actor getting
                                out */
    e_fx     door_ahead;     /* the door is this far ahead of the centre, on the
                                left side */

    /* Running actors over (see above). */
    e_fx     crush_speed;      /* m/s of impact that hurts; E_FX_MAX: never */
    e_fx     crush_kill_speed; /* m/s of impact that kills */
    int32_t  crush_damage;     /* health per m/s of impact */

    /* Follow camera while driving (e_play_camera_target). */
    e_fx     cam_dist;       /* distance from the focus */
    e_fx     cam_height;     /* focus height above the floor of the vehicle */
} e_vehicle_type;

/* ------------------------------------------------------------------------- */
/* Vehicle                                                                   */
/* ------------------------------------------------------------------------- */

/* e_vehicle.flags. */
#define E_VEHICLE_ACTIVE      0x01u  /* the slot is in use */
#define E_VEHICLE_PERSISTENT  0x02u  /* never despawned by the AI's spawner */
#define E_VEHICLE_LAST_DRIVEN 0x04u  /* the vehicle the player got into last:
                                        e_vehicle_try_enter sets it with
                                        E_VEHICLE_PERSISTENT (unless it was
                                        persistent already) and clears both from
                                        the previous such vehicle */
#define E_VEHICLE_CONTACT     0x08u  /* internal: touched a wall in its last
                                        step */
#define E_VEHICLE_SUNK        0x10u  /* went into water (e_world_in_water at
                                        its centre): it no longer moves, its
                                        driver drowned and no one gets in */
#define E_VEHICLE_GAME_FLAGS  0xE0u  /* free for the game */

/* No lane (e_drive_brain.lane). */
#define E_LANE_NONE           0xFFFFu

/*
 * The state of a driving controller, owned by the AI's traffic (e_ai.h gives the
 * fields their meaning): zeroed by e_vehicle_spawn except lane = next_lane =
 * E_LANE_NONE. Lane ids are those of the road graph (e_roads.h). A game that
 * drives vehicles itself may use it for the ones the AI does not drive.
 */
typedef struct e_drive_brain {
    uint16_t lane;          /* the lane followed, or E_LANE_NONE */
    uint16_t next_lane;     /* the lane chosen at its end node, or E_LANE_NONE */
    e_fx     along;         /* metres from the start of `lane` */
    uint16_t timer;         /* a countdown or phase, units chosen by the owner */
    uint8_t  mode;          /* its state, 0 = just spawned */
    uint8_t  arg;           /* a free byte for the current mode */
    uint16_t hold;          /* a node it has the right to cross, or E_LANE_NONE */
    uint8_t  wait;          /* decisions spent waiting */
    uint8_t  flags;         /* bits of its owner's */
} e_drive_brain;

/* One vehicle: 60 bytes on the 32-bit targets. */
typedef struct e_vehicle {
    e_body   body;          /* (x, z) the centre, y the floor (the prefab
                               pivot); vy and on_ground for falls; half_w and
                               height are the type's (the length is
                               type->half_l) */
    e_angle  heading;       /* facing */
    uint16_t prefab;        /* what is drawn: the type's prefab, which the game
                               may replace for one vehicle */
    e_fx     speed;         /* signed m/s along the heading (+ = forwards) */
    e_fx     steer;         /* current steering in [-1, 1] (+ = left) */
    uint8_t  flags;         /* E_VEHICLE_* */
    int8_t   driver;        /* index of the actor driving it, or -1 */
    uint8_t  type;          /* index into e_vehicles_config.types */
    uint8_t  pad;
    e_drive_brain brain;    /* the driving controller's private state */
} e_vehicle;

/* ------------------------------------------------------------------------- */
/* Module                                                                    */
/* ------------------------------------------------------------------------- */

/* What e_vehicles_init needs: a const struct of the game's. */
typedef struct e_vehicles_config {
    const e_vehicle_type *types;  /* read in place: static storage */
    uint8_t ntypes;               /* 1 .. E_MAX_VEHICLE_TYPES */
    uint8_t capacity;             /* vehicles at once, 1 .. E_MAX_VEHICLES;
                                     each costs sizeof(e_vehicle) of persistent
                                     heap */
    uint8_t npools;
    const e_type_pool *pools;     /* as e_actors_config.pools, for the key `type`
                                     of vehicle_spawner */
} e_vehicles_config;

/*
 * Starts the module, after e_actors_init, from g_init: allocates the pool,
 * empty. `cfg` and its types must stay valid as long as the engine runs.
 * Returns 0, changing nothing, without the actors, on a NULL or invalid
 * configuration or type, when the module already runs, or when the heap is full.
 */
int e_vehicles_init(e_engine *e, const e_vehicles_config *cfg);

/* Empties the pool. No event is sent. Actors in vehicles are not touched: reset
 * them too (e_play_reset resets both). */
void e_vehicles_reset(e_engine *e);

/*
 * Takes a free slot and puts an empty vehicle of type `type` on the floor at
 * (x, z) (its centre) facing `heading`, stopped, with the type's prefab.
 * `flags` adds to E_VEHICLE_ACTIVE. The floor is the highest one under it that
 * is at most E_STEP_MAX above the ground at its centre (a vehicle spawned
 * against a wall is not put on top of it); the caller picks a clear spot (one
 * that overlaps a wall can drive out of it but not further in). Sends
 * E_PLAY_VEHICLE_SPAWNED. Returns the index, or -1 when the pool is full or
 * `type` is invalid.
 */
int e_vehicle_spawn(e_engine *e, int type, e_fx x, e_fx z, e_angle heading, uint8_t flags);

/*
 * Frees vehicle `index`. Its driver, if any, is removed too when the spawner may
 * despawn it (e_actor_can_despawn); otherwise (the player, a persistent actor)
 * the driver gets out first, as e_vehicle_exit. Then sends
 * E_PLAY_VEHICLE_REMOVING. Returns 1 when removed, 0 on an invalid or free slot.
 */
int e_vehicle_remove(e_engine *e, int index);

/* The slot `index` (active or not), or NULL when out of range. */
e_vehicle *e_vehicle_get(e_engine *e, int index);

/* The index of a vehicle of the pool. */
int e_vehicle_index(e_engine *e, const e_vehicle *v);

/* Number of active vehicles; slots of the pool (0 without the module). */
int e_vehicle_count(e_engine *e);
int e_vehicle_capacity(e_engine *e);

/* The type of an active vehicle. */
const e_vehicle_type *e_vehicle_type_of(e_engine *e, const e_vehicle *v);

/* ------------------------------------------------------------------------- */
/* Driving                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * Moves an active vehicle by dt seconds with intent `in` (its driver's, or a
 * zero one without a driver): the physics above. With E_INTENT_USE the driver
 * gets out first and the vehicle rolls on. While it has a driver, it keeps the
 * driver's body at the vehicle (x, z of the centre, y of the floor), the
 * driver's heading equal to its own and the driver's speed at 0, so the actor
 * is where its vehicle is. A vehicle that ends the step on the ground with its
 * centre in water (e_world_in_water) sinks: E_VEHICLE_SUNK, speed and steering
 * 0, its driver drowned (e_actor_drown); a sunk vehicle is no longer moved.
 */
void e_vehicle_step(e_engine *e, e_vehicle *v, const e_intent *in, e_fx dt);

/*
 * Steps every active vehicle with its driver's intent (a zero one without a
 * driver), then clears the driver's one-shot bits (e_play_update does it). A
 * vehicle driven by actor `frozen` is not moved; -1 for none.
 */
void e_vehicles_update(e_engine *e, e_fx dt, int frozen);

/*
 * Actor `actor`, alive and on foot, tries to get into the nearest vehicle
 * within its type's enter_dist (and enter_dy), never a sunk one. A vehicle another actor drives,
 * unless it is the player, has that driver thrown out first, as e_vehicle_exit:
 * it goes back to its default_ctrl with a zero intent. A vehicle the player
 * drives is never taken. On success the actor gets E_ACTOR_IN_VEHICLE and
 * `vehicle`, the vehicle gets `driver`, E_PLAY_VEHICLE_ENTERED is sent and the
 * vehicle's index returned; -1 otherwise. The actor keeps its controller.
 */
int e_vehicle_try_enter(e_engine *e, int actor);

/*
 * The driver of vehicle `index` gets out: put on the floor next to the driver's
 * door (left side), or on the other side, behind or in front when that is in a
 * wall or on another vehicle, facing the vehicle's heading (its centre when
 * every spot is blocked). E_ACTOR_IN_VEHICLE cleared, vehicle = -1, driver =
 * -1, E_PLAY_VEHICLE_LEFT sent. Does nothing without a driver or on an invalid
 * slot.
 */
void e_vehicle_exit(e_engine *e, int index);

/*
 * The probes of the vehicle that are in a wall at its current pose (bit i =
 * probe i): 0 when it is clear. For spawners and tests.
 */
unsigned e_vehicle_blocked(e_engine *e, const e_vehicle *v);

/* Queues every active vehicle for the next e_render (one dynamic object each,
 * called by e_play_draw). */
void e_vehicles_draw(e_engine *e);

#endif /* E_VEHICLE_H */
