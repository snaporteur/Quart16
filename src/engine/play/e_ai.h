/*
 * e_ai.h - the AI of a living world: pedestrians walking the pavements, drivers
 * following the lanes, the spawner that keeps both around the camera, and the
 * alerts that make pedestrians flee.
 *
 * Units as in e_actor.h: e_fx metres, m/s and seconds; e_angle with 65536 = one
 * turn, 0 = north (-Z), counter-clockwise.
 *
 * Two parts, started from g_init:
 *   e_ai_init          the walkers (needs the actors);
 *   e_ai_traffic_init  the drivers and their cars, on top of it (needs the
 *                      vehicles, and a road graph in the scene to spawn any).
 * A game with pedestrians only never links the traffic.
 *
 * ---------------------------------------------------------------------------
 * What the AI does
 * ---------------------------------------------------------------------------
 * A brain never moves anything itself: it writes the intent of the actor it
 * controls, and e_play_update applies it every frame (on foot or at the wheel).
 * Between two decisions the last intent keeps being applied, so a brain thinks
 * only a few times per second.
 *   - Walkers (ctrl == E_CTRL_AI, on foot): walk on the walkable cells (the
 *     scene's walk grid), turn at corners and edges, flee from a vehicle or
 *     the player that comes close, and from alerts.
 *   - Drivers (ctrl == E_CTRL_AI in a vehicle): follow the right-hand lanes of
 *     the road graph (e_roads.h), keep a gap to what is ahead, choose a lane at
 *     each node. The lane state lives in the vehicle (e_vehicle.brain), the
 *     intent in the driver.
 *   - Spawner: fills the pools in the active chunks, out of view, between
 *     spawn_min_dist and spawn_max_dist from the camera; despawns what is
 *     farther than despawn_dist or hidden for too long; removes its corpses.
 *     It never removes an actor for which e_actor_can_despawn is 0 (persistent,
 *     the player), nor a persistent or last-driven vehicle.
 *   - Actors with another controller (player, script, game) are left alone.
 *
 * ---------------------------------------------------------------------------
 * Ownership
 * ---------------------------------------------------------------------------
 * The module owns e_actor.brain and e_vehicle.brain, the intent of the actors
 * it controls, and its own state (timers, random numbers, one byte per actor
 * and vehicle slot), allocated from the engine heap by e_ai_init.
 *
 * ---------------------------------------------------------------------------
 * Walker brain (e_actor.brain, ctrl == E_CTRL_AI, on foot)
 * ---------------------------------------------------------------------------
 *   mode      E_AI_WALK_*.
 *   arg       bits 0-1: the walking direction, E_AI_DIR_* (a quarter turn each:
 *             heading = dir * E_ANGLE_QUARTER); E_AI_ALERTED: target_x,
 *             target_z hold the point of an alert to flee from, read (and the
 *             bit cleared) at the next decision; E_AI_URGENT: think at the next
 *             frame, out of the round robin.
 *   timer     a deadline in ticks of 1/32 s of the AI's clock (16 bits,
 *             compared with wrap-around), for WAIT and FLEE.
 *   target_x, target_z   the cell centre it walks to.
 * A walker strolls from cell to cell along the four axes, up to ahead_cells
 * ahead, on walkable cells only and right of their middle, so that two that meet
 * pass. Where the next cell is not walkable it goes to its point of the cell,
 * then turns to a perpendicular walkable direction (at random, preferring one
 * that runs E_AI_BRANCH_RUN cells or more), or back. 1 in turn_odds it takes such
 * a branch. One decision in pause_odds is a pause of 1 to 3 s, during which it may
 * choose a place of the neighbourhood and find its way there. It only steps onto
 * a crossing when no vehicle comes, and goes elsewhere after cross_time. Every
 * frame a cheap reflex looks for threats, and probes the cell just ahead: if it
 * is not walkable, is a crossing it did not look at, or, off the pavement, is a
 * wall, the move is cut and the brain thinks at the next frame. Off the pavement
 * it walks back to the nearest walkable cell within search_cells. When it does
 * not move although it wants to, it tries another way.
 *
 * Threats (e_ai_threat.c), from the moving vehicles:
 *   - one that would be on it within dodge_time: it steps aside (E_AI_WALK_DODGE;
 *     1 in freeze_odds stands there), then flees unless it was the traffic. The
 *     traffic is no threat to a walker on the pavement;
 *   - one that somebody else than the AI drives on the pavement, within
 *     flee_vehicle_dist, or the player on foot within flee_player_dist: it runs
 *     along the walkable direction that leads farthest away, for flee_time after
 *     the last threat.
 *
 * Attacks (E_AI_ORDER_ATTACK). What the actor attacks with is the game's: the
 * configuration gives a function that tells how far it reaches (0: it has nothing)
 * and the intent bits that use it. The actor runs to its target, by anywhere, until
 * it sees it within three quarters of its reach; it then stands, faces it every
 * frame and sets the bits while it does, until the target is out of reach or of
 * sight, or in a vehicle (it then goes on following it). Nothing frightens it. At
 * the wheel it drives there and gets out near its target, unless that one drives.
 * The order is done when the target is dead, and fails when its slot is freed.
 *
 * Paths (e_ai_path.c): a breadth-first search in a window of E_AI_PATH_SIDE cells
 * around the walker, one search at a time, E_AI_PATH_CELLS cells per frame. The
 * walker keeps the first E_AI_PATH_STEPS steps, and asks again at their end.
 *
 * ---------------------------------------------------------------------------
 * Alerts and corpses
 * ---------------------------------------------------------------------------
 *   - e_ai_alert(x, z, radius): drivers within it panic, every walker flees from
 *     (x, z) for alert_flee_time (a later deadline is kept), and thinks at the
 *     next frame. The module alerts by itself around a death
 *     (death_alarm_radius) and around an actor hit by a vehicle that survives
 *     (hit_alarm_radius); a game alerts for its own dangers (a gunshot).
 *   - Dead actors never think and frighten nobody (a dead player is no threat).
 *     A driver killed at the wheel is thrown out: the vehicle, without a
 *     driver, coasts to a stop and the spawner treats it as an empty one.
 *   - Drivers still brake for every actor on foot ahead of them, corpses
 *     included.
 *   - The spawner removes a dead walker of its own once its dead_time reaches
 *     corpse_time, once it has been hidden for corpse_hidden_limit spawner runs,
 *     or beyond despawn_dist. Never the player, persistent or script actors. A
 *     corpse holds its slot until then.
 *
 * ---------------------------------------------------------------------------
 * Driver brain (e_vehicle.brain, driver ctrl == E_CTRL_AI)
 * ---------------------------------------------------------------------------
 *   mode      E_AI_DRIVE_*.
 *   lane      the lane it follows (e_roads.h), next_lane the exit already chosen
 *             at its end node (the way of its order, else at random).
 *   along     metres along `lane` (projection of the vehicle's centre).
 *   arg       decisions spent stuck (no progress while it wants to move).
 *   timer     the phase of E_AI_DRIVE_UTURN; decisions left of BACK and of a panic.
 *   hold      the junction it may cross; wait: decisions spent waiting.
 *   flags     E_AI_DRIVE_PASS, E_AI_DRIVE_PANIC.
 * The path is `lane`, then the straight connector from its end to the start of
 * next_lane across the node, then next_lane. The vehicle steers towards the
 * point of that path look + 0.5 s * speed ahead of its own projection. Speed:
 * cruise_speed; before a left or right turn it slows to turn_speed (uturn_speed
 * for the U-turn of a dead end) and keeps that speed across the node. A dead end
 * (the only exit is the U-turn) is a three-point turn: forwards with full left
 * lock until a quarter turn or the end of the road ahead, then reverse with full
 * right lock until it faces back, then the reverse lane. It slows down and stops
 * behind what is in its way, seen along its path: vehicles, actors on foot, and
 * whoever is on a crossing of its half of the road. Round what is parked it goes
 * by the left when nobody comes. It asks for its turn at a junction and stops
 * stop_back before it until it has it (E_AI_TURN_THINKS at most). Stuck, it backs
 * out, then looks for a lane again. The brain
 * writes only the driver's intent (move = throttle or brake, turn = steering):
 * move > 0 asks for a fraction of the type's max_speed, move < 0 brakes in
 * proportion to the speed to lose, so that an intent held until the next
 * decision never turns into reverse. A vehicle the player took is not AI any
 * more: its driver's ctrl is E_CTRL_PLAYER. The driver's own actor brain is
 * zeroed at every decision, so that, thrown out of its vehicle, it decides at
 * once as a walker.
 *
 * ---------------------------------------------------------------------------
 * Spawner (inside e_ai_update, every spawn_period frames)
 * ---------------------------------------------------------------------------
 *   - Distances are horizontal, from the engine camera.
 *   - Despawns its walkers and vehicles (not persistent nor last driven; no
 *     driver or an AI one) farther than despawn_dist, or hidden (out of the
 *     view and farther than spawn_min_dist) for hidden_limit runs.
 *   - Spawns at most one vehicle and one walker per run, out of the view, in the
 *     active chunks: walkers on a walkable cell centre, vehicles on a random
 *     lane point with a new driver that gets in through e_vehicle_try_enter.
 *     Types are picked at random among the configured ones.
 *   - Budgets: free_actors actor slots and free_vehicles vehicle slots always
 *     stay free (for the player, story actors, a vehicle the player takes).
 *     Vehicles come first, up to `vehicles`. Walkers fill the rest, up to
 *     `walkers`; once a vehicle has spawned, the walker target drops so that
 *     all the drivers fit (extra walkers are despawned when hidden).
 *
 * ---------------------------------------------------------------------------
 * Thinking budget
 * ---------------------------------------------------------------------------
 * A round robin over the actor slots then the vehicle slots runs
 * thinks_per_frame decisions per frame, plus at most urgent_per_frame urgent
 * ones (the reflex, new walkers). Random numbers come from a xorshift32 of the
 * module, seeded with the config's seed (or e_ai_seed).
 *
 * The lists of types below are drawn from at random: a type listed several times
 * comes more often. A type that is already in the world is drawn again, once, so
 * the same one is seen twice less often.
 */
#ifndef E_AI_H
#define E_AI_H

#include "e_engine.h"
#include "e_actor.h"
#include "e_vehicle.h"
#include "e_world.h"

/* ------------------------------------------------------------------------- */
/* Configuration                                                             */
/* ------------------------------------------------------------------------- */

/* The walkers and the spawner: a const struct of the game's. */
typedef struct e_ai_config {
    /* Population. */
    const uint8_t *walker_types;  /* actor types the spawner creates, in place */
    uint8_t  nwalker_types;       /* >= 1 */
    uint8_t  walkers;             /* walkers wanted at once */
    uint8_t  free_actors;         /* actor slots the spawner never takes */

    /* Spawner. */
    e_fx     spawn_min_dist;      /* spawn only farther than this */
    e_fx     spawn_max_dist;      /* ... and nearer than this, > spawn_min_dist
                                     (keep it inside the draw distance) */
    e_fx     despawn_dist;        /* despawn farther than this */
    uint8_t  spawn_period;        /* frames between two runs, >= 1 */
    uint8_t  spawn_tries;         /* random places tried per spawn */
    uint8_t  hidden_limit;        /* runs out of view before a despawn */
    uint8_t  corpse_hidden_limit; /* the same for a corpse */
    e_fx     corpse_time;         /* seconds before a corpse is removed */

    /* Thinking budget, decisions per frame. */
    uint8_t  thinks_per_frame;    /* round robin, >= 1 */
    uint8_t  urgent_per_frame;    /* out of the round robin */

    /* Walkers. */
    e_fx     walk_move;           /* intent.move while walking, 0 .. 1 */
    uint8_t  ahead_cells;         /* cells of look-ahead, >= 1 */
    uint8_t  search_cells;        /* cells searched to get back to the
                                     pavement */
    uint16_t pause_odds;          /* 1 decision in this many pauses; 0: never */
    uint16_t turn_odds;           /* 1 in this many turns at a branch; 0:
                                     never */
    e_fx     cross_time;          /* seconds it waits for the cars at a
                                     crossing before it goes elsewhere */
    e_fx     flee_vehicle_dist;   /* metres, from a vehicle somebody else than
                                     the AI drives on the pavement */
    e_fx     dodge_time;          /* it steps aside from what would be on it
                                     within this time, in seconds */
    uint8_t  freeze_odds;         /* 1 in this many stands there instead; 0:
                                     never */
    e_fx     flee_player_dist;    /* from the player on foot; 0: no fear */
    e_fx     flee_time;           /* seconds of flight after the last threat */

    /* Alerts. */
    e_fx     alert_flee_time;     /* seconds of flight after an alert */
    e_fx     death_alarm_radius;  /* metres around a death; 0: none */
    e_fx     hit_alarm_radius;    /* around an actor a vehicle hurt; 0: none */

    /* Attacks. */
    e_fx   (*attack_range)(e_engine *e, int actor); /* metres the actor reaches
                                     with what it holds, 0: nothing to attack with;
                                     NULL: nobody can be told to attack */
    uint16_t attack_buttons;      /* intent bits that attack (E_INTENT_GAME) */

    uint32_t seed;                /* random seed, not 0 */
} e_ai_config;

/* The traffic: a const struct of the game's. */
typedef struct e_traffic_config {
    /* Population. */
    const uint8_t *vehicle_types; /* vehicle types spawned, read in place */
    uint8_t  nvehicle_types;      /* >= 1 */
    const uint8_t *driver_types;  /* actor types of their drivers */
    uint8_t  ndriver_types;       /* >= 1 */
    uint8_t  vehicles;            /* AI vehicles wanted at once */
    uint8_t  free_vehicles;       /* vehicle slots the spawner never takes */

    /* Driving. */
    e_fx     cruise_speed;        /* m/s */
    e_fx     turn_speed;          /* m/s through a left or right turn */
    e_fx     uturn_speed;         /* m/s through a U-turn */
    e_fx     look;                /* look-ahead at rest, metres */
    e_fx     gap;                 /* bumper gap kept behind a stopped
                                     vehicle */
    e_fx     pass_room;           /* kept besides behind what is parked in the
                                     way, to drive round it */
    e_fx     stop_back;           /* from the bumper to the junction while it
                                     waits for its turn (before the crossing) */
    e_fx     walker_gap;          /* gap kept before an actor on foot */
    e_fx     lane_search;         /* e_road_nearest_lane radius */
} e_traffic_config;

/* ------------------------------------------------------------------------- */
/* Brain states                                                              */
/* ------------------------------------------------------------------------- */

/* e_actor.brain.mode of a walker. */
enum {
    E_AI_WALK_NEW = 0,      /* just spawned: decide now */
    E_AI_WALK_GO = 1,       /* walking to the target */
    E_AI_WALK_WAIT = 2,     /* standing until the deadline */
    E_AI_WALK_FLEE = 3,     /* running away until the deadline */
    E_AI_WALK_RETURN = 4,   /* off the pavement, walking back to it */
    E_AI_WALK_CROSS = 5,    /* waiting for the cars before a crossing */
    E_AI_WALK_DODGE = 6,    /* stepping aside from a vehicle */
    E_AI_WALK_ORDER = 7     /* carrying out an order */
};

/* Directions of e_actor.brain.arg (bits 0-1), a quarter turn each from north,
 * and its flags. */
enum { E_AI_DIR_N = 0, E_AI_DIR_W = 1, E_AI_DIR_S = 2, E_AI_DIR_E = 3 };
#define E_AI_URGENT   0x80u
#define E_AI_ALERTED  0x40u
#define E_AI_CROSS    0x20u     /* it looked: it may step onto the crossing */
#define E_AI_FROZEN   0x10u     /* E_AI_WALK_DODGE: it does not move */
#define E_AI_SHAKEN   0x08u     /* E_AI_WALK_DODGE: it flees afterwards */
#define E_AI_AIMING   0x04u     /* E_AI_WALK_ORDER: it attacks from where it stands */

/* Orders (e_ai_order). */
enum {
    E_AI_ORDER_WANDER = 0,  /* the default: strolls, or drives anywhere */
    E_AI_ORDER_STAY = 1,    /* stands, or stops its vehicle */
    E_AI_ORDER_GOTO = 2,    /* goes to a point, by the pavements or the roads */
    E_AI_ORDER_FOLLOW = 3,  /* follows an actor, on foot or at the wheel */
    E_AI_ORDER_FLEE = 4,    /* runs, or drives, away from a point */
    E_AI_ORDER_ATTACK = 5   /* goes to an actor and attacks it */
};

/* Flags of an order. */
#define E_AI_ORDER_RUN      0x01u   /* runs (or drives fast) */
#define E_AI_ORDER_ANYWHERE 0x02u   /* on foot: not only on the walkable cells */
#define E_AI_ORDER_CALM     0x04u   /* nothing frightens it */

/* State of an order (e_ai_order_state). */
enum {
    E_AI_ORDER_BUSY = 0,    /* being carried out */
    E_AI_ORDER_DONE = 1,    /* GOTO arrived, FLEE is far enough, the target of
                               ATTACK is dead: it waits there */
    E_AI_ORDER_FAILED = 2   /* no way, or the actor to follow or attack is gone */
};

/* e_vehicle.brain.mode of a driver. */
enum {
    E_AI_DRIVE_NEW = 0,     /* just spawned: find the nearest lane */
    E_AI_DRIVE_LANE = 1,    /* following `lane` */
    E_AI_DRIVE_NODE = 2,    /* crossing the end node towards next_lane */
    E_AI_DRIVE_LOST = 3,    /* no lane near: brake, look again */
    E_AI_DRIVE_UTURN = 4,   /* three-point turn at a dead end (timer = 0:
                               forwards, full left; 1: reverse, full right),
                               then next_lane */
    E_AI_DRIVE_BACK = 5     /* stuck: reversing for `timer` decisions */
};

/* e_vehicle.brain.flags of a driver. */
#define E_AI_DRIVE_PASS  0x01u  /* on the left of the road, round something parked */
#define E_AI_DRIVE_PANIC 0x02u  /* getting away: fast, and without taking turns */

/* ------------------------------------------------------------------------- */
/* Module                                                                    */
/* ------------------------------------------------------------------------- */

/*
 * Starts the walkers and the spawner, after e_actors_init, from g_init. `cfg`
 * and what it points to must stay valid as long as the engine runs. The module
 * starts enabled, seeded with
 * cfg->seed. Returns 0, changing nothing, without the actors, on a NULL or
 * invalid configuration, when it already runs, or when the heap is full.
 */
int e_ai_init(e_engine *e, const e_ai_config *cfg);

/*
 * Adds the traffic to the AI, after e_ai_init and e_vehicles_init, from g_init.
 * Returns 0, changing nothing, without them, on a NULL or invalid
 * configuration, or when it runs already.
 */
int e_ai_traffic_init(e_engine *e, const e_traffic_config *cfg);

/* Restarts the spawner and the brain scheduling: clock, round robin, hidden
 * counters and random numbers (from the last seed). Brains and pools are not
 * touched. The enabled switch stays. */
void e_ai_reset(e_engine *e);

/* Sets the random seed (0 means the config's) and restarts the sequence. Kept by
 * e_ai_reset: for tests and replays. */
void e_ai_seed(e_engine *e, uint32_t seed);

/* Turns the whole of e_ai_update on (1, the default) or off (0: no spawn, no
 * despawn, no brain), for tests, tools and scripted scenes. */
void e_ai_set_enabled(e_engine *e, int enabled);

/* Removes what the spawner may despawn, wherever it is: its walkers, corpses and
 * vehicles (to clear the stage for a cutscene). */
void e_ai_clear(e_engine *e);

/*
 * Once per frame, before the actors move (e_play_update does it): despawns and
 * spawns, runs the walkers' reflex and urgent decisions, then thinks_per_frame
 * decisions in round robin. dt is the frame's time step.
 */
void e_ai_update(e_engine *e, e_fx dt);

/*
 * Brings an actor the way the spawner does: out of the view, on a walkable cell of the
 * ring around the camera. It tries spawn_tries places. `flags` as in e_actor_spawn. The
 * free slots of the configuration stay free: a hidden walker of the spawner makes room.
 * Returns its index, or -1: no place, nobody to make room, the AI off. From the frame's code, not from the play listener.
 */
int e_ai_spawn_walker(e_engine *e, int type, uint8_t flags);

/* The same for a vehicle on a lane, with a driver; `flags` (E_ACTOR_PERSISTENT or 0)
 * are the driver's, and E_VEHICLE_PERSISTENT goes with E_ACTOR_PERSISTENT. Returns the
 * driver's index, or -1. Needs the traffic. */
int e_ai_spawn_driver(e_engine *e, int vehicle_type, int actor_type, uint8_t flags);

/* A type drawn from a pool of actors (of vehicles with `vehicles`), as the spawner draws
 * its own; -1 from an empty one, or without the AI. */
int e_ai_pick_type(e_engine *e, int vehicles, const e_type_pool *pool);

/* One decision of a walker on foot now: writes a->intent and a->brain. */
void e_ai_think(e_engine *e, e_actor *a);

/* One decision of the AI driver of vehicle v now (`driver` = its driver):
 * writes driver->intent and v->brain. Needs the traffic. */
void e_ai_drive(e_engine *e, e_vehicle *v, e_actor *driver);

/*
 * A danger at (x, z) (a gunshot, an explosion): every living walker within
 * `radius` (horizontal metres) flees from it, for alert_flee_time. Works while
 * the AI is disabled too (it only writes the brains); does nothing without the
 * AI.
 */
void e_ai_alert(e_engine *e, e_fx x, e_fx z, e_fx radius);

/*
 * Gives an order to an actor of the AI, on foot or at the wheel: kind is
 * E_AI_ORDER_WANDER..., (x, z) the point of GOTO and FLEE, `target` the actor of
 * FOLLOW and ATTACK, flags E_AI_ORDER_RUN... (ATTACK is always RUN, ANYWHERE and
 * CALM). It replaces the previous one. A threatened actor
 * reacts first (unless CALM), then goes on. The order is kept when it gets in or
 * out of a vehicle and lost when its slot is freed. Returns 0 for an actor that
 * is not the AI's or is dead, or an invalid order.
 */
int e_ai_order(e_engine *e, int actor, int kind, e_fx x, e_fx z, int target, unsigned flags);

/* The state of an actor's order, E_AI_ORDER_BUSY...; BUSY without one. */
int e_ai_order_state(e_engine *e, int actor);

/* The kind of an actor's order. */
int e_ai_order_kind(e_engine *e, int actor);

/* The actor of its order (FOLLOW, ATTACK), or -1. */
int e_ai_order_target(e_engine *e, int actor);

/* ------------------------------------------------------------------------- */
/* Queries                                                                   */
/* ------------------------------------------------------------------------- */

/* The centre of cell column or row c, in metres. */
static E_INLINE e_fx e_ai_cell_centre(int c)
{
    return (e_fx)((uint32_t)c << E_CELL_SHIFT) + E_CELL_SIZE / 2;
}

/* 1 when walkers may walk on cell (cx, cz) (E_CELL_WALK, from the
 * scene's walk grid). */
int e_ai_walkable(e_engine *e, int cx, int cz);

/* 1 for a living AI walker on foot. */
static E_INLINE int e_ai_is_walker(const e_actor *a)
{
    return (a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE | E_ACTOR_DEAD)) == E_ACTOR_ACTIVE &&
           a->ctrl == E_CTRL_AI;
}

/* The living AI driver of an active vehicle, or NULL. */
e_actor *e_ai_driver_of(e_engine *e, const e_vehicle *v);

#endif /* E_AI_H */
