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
 * Status (T11): g_ai.c is a stub. g_ai_update spawns nothing and thinks for
 * nobody, so the city is empty and every existing character keeps its
 * intent. T14 fills it in without changing game.c.
 */
#ifndef G_AI_H
#define G_AI_H

#include "e_engine.h"
#include "g_character.h"
#include "g_vehicle.h"

/* Spawn only farther than this from the camera (and out of view). */
#define G_AI_SPAWN_MIN_DIST   E_FX(18)
/* Despawn farther than this from the camera. */
#define G_AI_DESPAWN_DIST     (E_DRAW_DISTANCE + E_FX(8))
/* Brains that think per frame (round robin over the pools). At 24 fps and
 * 12 + 8 slots, 2 per frame is a decision every ~0.4 s per brain. */
#define G_AI_THINKS_PER_FRAME 2

/* Resets the spawner and the round robin (g_init, after the pools are
 * emptied). */
void g_ai_init(e_engine *e);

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

#endif /* G_AI_H */
