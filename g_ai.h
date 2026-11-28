/*
 * g_ai.h - pedestrian and driver brains, and the spawner (contract written
 * by task T11, implemented by T14).
 *
 * Units as in g_character.h: e_fx metres, m/s and seconds; e_angle with
 * 65536 = one turn, 0 = north (-Z), counter-clockwise.
 *
 * ---------------------------------------------------------------------------
 * What g_ai does
 * ---------------------------------------------------------------------------
 * A brain never moves anything itself: it writes the g_intent of the
 * character it controls, and game.c applies that intent every frame
 * (g_character_step on foot, g_vehicle_step for the car the character
 * drives). Between two decisions the last intent keeps being applied, so a
 * brain thinks only a few times per second.
 *
 *   - Pedestrians (ctrl == G_CTRL_PEDESTRIAN, on foot): walk on the cells
 *     whose ground is the sidewalk (DATA_GROUND_SIDEWALK in data.h), turn at
 *     corners and edges, flee from a car or the player that comes close.
 *   - Drivers (ctrl == G_CTRL_PEDESTRIAN and G_CHAR_IN_VEHICLE): follow the
 *     right-hand lanes of the road graph (src/e_roads.h, task T12), keep a
 *     gap to the car ahead, choose a lane at each node. The lane state lives
 *     in the car (g_vehicle.brain); the intent in the driver.
 *   - Spawner: fills the pools in the active chunks, out of view and more
 *     than G_AI_SPAWN_MIN_DIST from the camera; despawns what is farther than
 *     G_AI_DESPAWN_DIST or off-screen for too long, never a character for
 *     which g_character_can_despawn is 0 nor a G_VEH_PERSISTENT car.
 *   - G_CTRL_PLAYER, G_CTRL_SCRIPT and G_CTRL_NONE characters are left
 *     alone (their intent is not touched).
 *
 * ---------------------------------------------------------------------------
 * Ownership
 * ---------------------------------------------------------------------------
 *   - g_ai.c owns g_character.brain, g_vehicle.brain, the intent of the
 *     characters it controls, and its own static state (spawner timers, the
 *     round-robin cursor), reset by g_ai_init.
 *   - The meaning of the brain fields (mode values, timer units) is defined
 *     and documented by T14, here, without changing the struct sizes.
 *
 * Status (T14): implemented in g_ai.c, on the road graph of src/e_roads.h
 * (T12) and the cars of g_vehicle.c (T13).
 *
 * ---------------------------------------------------------------------------
 * Pedestrian brain (g_character.brain, ctrl == G_CTRL_PEDESTRIAN, on foot)
 * ---------------------------------------------------------------------------
 *   mode      G_AI_PED_* below.
 *   arg       bits 0-1: the walking direction, G_AI_DIR_* (a quarter turn
 *             each: heading = dir * E_ANGLE_QUARTER); bit 6 (G_AI_ALERTED):
 *             target_x, target_z hold the point of an alert to flee from,
 *             read (and the bit cleared) at the next decision; bit 7
 *             (G_AI_URGENT): think at the next frame, out of the round robin.
 *   timer     a deadline in ticks of 1/32 s of g_ai's clock (16 bits,
 *             compared with wrap-around), for WAIT and FLEE.
 *   target_x, target_z   the cell centre it walks to.
 * The pedestrian walks from cell centre to cell centre along the four axes,
 * up to G_AI_PED_AHEAD cells ahead, on sidewalk cells only. Where the next
 * cell is not sidewalk (a corner, the end of the sidewalk) it first goes to
 * the centre of its cell, then turns to a perpendicular sidewalk direction
 * (at random, preferring one that runs 3 cells or more over the width of
 * the sidewalk), or back when there is none. Now and then (1 in
 * G_AI_PED_TURN_ODDS) it takes a side branch of 3 cells or more. One
 * decision in G_AI_PED_PAUSE_ODDS is a pause of 1 to 3 s.
 * Every frame (not only when it thinks) a cheap reflex probes the cell just
 * ahead of the feet: if it is not sidewalk (or, for a pedestrian that is not
 * on the sidewalk any more, if it is a wall), the move is cut and the brain
 * thinks at the next frame. That keeps pedestrians off the road between two
 * decisions.
 * A car within G_AI_FLEE_CAR_DIST (G_AI_FLEE_FAST_DIST when it moves) or the
 * player on foot within G_AI_FLEE_PLAYER_DIST makes it run (G_INTENT_RUN)
 * along the sidewalk direction that leads farthest away, for G_AI_FLEE_TIME
 * after the last threat; then it calms down and walks again.
 * A pedestrian off the sidewalk (a driver thrown out of its car on the road)
 * walks back to the nearest sidewalk cell within G_AI_PED_SEARCH cells.
 *
 * ---------------------------------------------------------------------------
 * Death and alerts (M6, task T16)
 * ---------------------------------------------------------------------------
 *   - g_ai_alert(x, z, radius): every living AI pedestrian on foot within
 *     the radius switches to G_AI_PED_FLEE for G_AI_ALERT_FLEE_TIME (an
 *     earlier deadline is pushed back, never shortened), running away from
 *     (x, z), and thinks at the next frame (G_AI_URGENT). Callers: a death
 *     (g_character_kill, G_AI_DEATH_ALARM_RADIUS), a pedestrian hit by a car
 *     that survives (g_vehicle.c, G_AI_CRASH_ALARM_RADIUS), every shot
 *     (g_weapon.c, G_WPN_ALARM_RADIUS).
 *   - Dead characters never think, never run the reflex, never frighten
 *     anyone (a dead player is no threat). An AI driver killed in its car is
 *     thrown out (g_character_kill): the car has no driver, so it is not
 *     AI-driven any more and coasts to a stop; the spawner treats it as an
 *     empty car.
 *   - Drivers still brake for every character on foot in their corridor,
 *     corpses included (a body on the road stops traffic until it is gone).
 *   - Corpses: the spawner removes a dead AI pedestrian on foot (ctrl
 *     G_CTRL_PEDESTRIAN, g_character_can_despawn) once its dead_time reaches
 *     G_AI_CORPSE_TIME, or once it has been hidden (out of view and farther
 *     than G_AI_SPAWN_MIN_DIST) for G_AI_CORPSE_HIDDEN_LIMIT spawner runs, or
 *     beyond G_AI_DESPAWN_DIST. Never the player (it is revived by game.c),
 *     persistent or script characters (their owner decides). A corpse holds
 *     its slot until then: it counts as a character the spawner does not
 *     own in the budgets below.
 *
 * ---------------------------------------------------------------------------
 * Driver brain (g_vehicle.brain, driver ctrl == G_CTRL_PEDESTRIAN)
 * ---------------------------------------------------------------------------
 *   mode      G_AI_DRV_* below.
 *   lane      the lane it follows (e_roads.h), next_lane the exit already
 *             chosen at its end node (at random, e_road_next_lane).
 *   along     metres along `lane` (projection of the car's centre).
 *   arg       thinks spent stuck (no progress while it wants to move).
 *   timer     the phase of G_AI_DRV_UTURN.
 * The path is: `lane`, then the straight connector from its end to the start
 * of next_lane across the node, then next_lane. The car steers towards the
 * point of that path G_AI_CAR_LOOK + 0.5 s * speed ahead of its own
 * projection. Speed: G_AI_CAR_CRUISE; before a left or right turn it slows
 * to G_AI_CAR_TURN_SPEED (G_AI_CAR_UTURN_SPEED for the U-turn of a dead end)
 * and keeps that speed across the node. A dead end (the only exit is the
 * U-turn) is a three-point turn: forward with full left lock until a
 * quarter turn or the end of the road ahead, then reverse with full right
 * lock until it faces back, then the reverse lane. It slows down and stops behind a car
 * or a character on foot in a corridor ahead of it. The brain only writes
 * the driver's intent (move = throttle / brake, turn = steering); the car
 * physics is g_vehicle.c's: move > 0 asks for a fraction of G_VEH_MAX_SPEED
 * (the wanted speed / 14 m/s), move < 0 brakes, proportionally to the
 * speed to lose so that an intent held until the next decision never turns
 * into reverse. A car the player took is not AI any more: its driver's ctrl
 * is G_CTRL_PLAYER and the brain is not called. The driver character's own
 * g_brain is zeroed at every decision while it drives, so that, thrown out
 * of its car (g_vehicle_try_enter does not touch the brain), it decides
 * again at once as a pedestrian (it runs from the car, then walks back to
 * the sidewalk).
 *
 * ---------------------------------------------------------------------------
 * Spawner (inside g_ai_update, every G_AI_SPAWN_PERIOD frames)
 * ---------------------------------------------------------------------------
 *   - Distances are horizontal, from the engine camera.
 *   - Despawns AI pedestrians (ctrl G_CTRL_PEDESTRIAN on foot) and AI cars
 *     (neither G_VEH_PERSISTENT nor G_VEH_LAST_DRIVEN, no driver or an AI
 *     driver) farther than
 *     G_AI_DESPAWN_DIST, or hidden (outside the view frustum and farther
 *     than G_AI_SPAWN_MIN_DIST) for G_AI_HIDDEN_LIMIT spawner runs.
 *     g_character_can_despawn is always checked: persistent characters, the
 *     player and the player's car are never removed, nor script characters.
 *   - Spawns at most one pedestrian and one car per run, out of the view
 *     frustum, between G_AI_SPAWN_MIN_DIST and G_AI_SPAWN_MAX_DIST, in the
 *     active chunks: pedestrians on a sidewalk cell centre, cars on a random
 *     lane point with a new AI driver character that gets in through
 *     g_vehicle_try_enter.
 *   - Budgets: G_AI_FREE_CHARS character slots and G_AI_FREE_VEHICLES car
 *     slots always stay free (for the player, story characters, a car the
 *     player takes). Cars come first: up to G_AI_CARS. Pedestrians fill the
 *     rest, up to G_AI_PEDESTRIANS; once a car has spawned, the pedestrian
 *     target drops so that G_AI_CARS drivers fit (extra pedestrians are
 *     despawned when hidden). With 12 characters that is 6 pedestrians and
 *     4 cars, or 8 pedestrians while no car could spawn yet.
 *
 * ---------------------------------------------------------------------------
 * Thinking budget
 * ---------------------------------------------------------------------------
 * A round robin over the 12 character and 8 car slots runs
 * G_AI_THINKS_PER_FRAME decisions per frame, plus at most
 * G_AI_URGENT_PER_FRAME urgent ones (the reflex above, new pedestrians).
 * Between two decisions the intents stay as they are.
 *
 * Random numbers: a xorshift32 of g_ai.c, seeded by g_ai_init with the last
 * g_ai_seed value (G_AI_SEED by default); never libc rand.
 */
#ifndef G_AI_H
#define G_AI_H

#include "e_engine.h"
#include "g_character.h"
#include "g_vehicle.h"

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

/* Spawner. */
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
#define G_AI_FLEE_CAR_DIST    E_FX(5)
#define G_AI_FLEE_FAST_DIST   E_FX(9)           /* a car faster than 1 m/s */
#define G_AI_FLEE_PLAYER_DIST E_FX_FRAC(5, 2)
#define G_AI_FLEE_TIME        E_FX(3)

/* Death and alerts (M6, T16; see "Death and alerts" above). */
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
#define G_AI_CAR_PED_GAP      E_FX_FRAC(3, 2)
#define G_AI_CAR_LANE_SEARCH  E_FX(8)           /* e_road_nearest_lane radius */

/* g_brain.mode of a pedestrian. */
enum {
    G_AI_PED_NEW = 0,       /* just spawned: decide now */
    G_AI_PED_WALK = 1,      /* walking to target */
    G_AI_PED_WAIT = 2,      /* standing until timer */
    G_AI_PED_FLEE = 3,      /* running away until timer */
    G_AI_PED_RETURN = 4     /* off the sidewalk, walking back to it */
};

/* Directions of g_brain.arg (bits 0-1), a quarter turn each from north. */
enum { G_AI_DIR_N = 0, G_AI_DIR_W = 1, G_AI_DIR_S = 2, G_AI_DIR_E = 3 };
#define G_AI_URGENT           0x80u
#define G_AI_ALERTED          0x40u   /* see g_brain.arg above */

/* g_drive_brain.mode. */
enum {
    G_AI_DRV_NEW = 0,       /* just spawned: find the nearest lane */
    G_AI_DRV_LANE = 1,      /* following `lane` */
    G_AI_DRV_NODE = 2,      /* crossing the end node towards next_lane */
    G_AI_DRV_LOST = 3,      /* no lane near: brake, look again */
    G_AI_DRV_UTURN = 4      /* three-point turn at a dead end (timer = 0:
                               forward, full left; 1: reverse, full right),
                               then next_lane */
};

/* Sets the seed g_ai_init uses (tests and replays). */
void g_ai_seed(uint32_t seed);

/* Turns the whole of g_ai_update on (1, the default) or off (0: no spawn,
 * no despawn, no brain), for tests and tools that drive characters
 * themselves. It survives g_ai_init. */
void g_ai_set_enabled(int enabled);

/* Resets the spawner and the round robin (g_init, after the pools are
 * emptied). */
void g_ai_init(e_engine *e);

/* Removes what the spawner may despawn, wherever it is: its pedestrians,
 * corpses and cars (a cutscene clears the stage with it). */
void g_ai_clear(e_engine *e);

/*
 * Called once per frame by game.c, after the player controller has written
 * the player's intent and before any character or car moves (see the frame
 * order in game.h). Despawns and spawns, then runs G_AI_THINKS_PER_FRAME
 * decisions in round robin: g_ai_think for pedestrians on foot, g_ai_drive
 * for cars with an AI driver. dt is the frame's time step (for timers).
 */
void g_ai_update(e_engine *e, e_fx dt);

/* One decision of a pedestrian on foot: writes ch->intent and ch->brain. */
void g_ai_think(e_engine *e, g_character *ch);

/* One decision of the AI driver of car v (driver = its driver character):
 * writes driver->intent and v->brain. */
void g_ai_drive(e_engine *e, g_vehicle *v, g_character *driver);

/*
 * A danger at (x, z) (a gunshot, a death, a car crash; M6): every living AI
 * pedestrian on foot within `radius` (horizontal metres) flees from it now,
 * for G_AI_ALERT_FLEE_TIME (see "Death and alerts" above). Works while the
 * AI is disabled too (it only writes the brains; they act once enabled).
 */
void g_ai_alert(e_engine *e, e_fx x, e_fx z, e_fx radius);

#endif /* G_AI_H */
