/*
 * e_play_classes.h - the entity classes of the gameplay modules, a set for
 * e_logic_config.sets (e_logic.h):
 *
 *   player           (entity 0) outputs for the player's actor; Hurt, Heal, Die
 *   npc_spawner      keeps one actor of a type: OnSpawn, OnDeath; with the AI,
 *                    GoTo, Follow, FleeFrom and Attack an entity, Stay, Wander,
 *                    then OnArrived (GoTo and FleeFrom), OnTargetDead (Attack)
 *   vehicle_spawner  keeps one vehicle of a type: OnSpawn, OnEntered
 *   trigger_hurt     hurts the player while inside (the interval comes first)
 *   item_pickup      taken by the player, on foot, that comes within `radius` of it:
 *                    OnTaken, E_PLAY_PICKUP_TAKEN (what it gives is the game's); it
 *                    disappears, and comes back after `respawn` seconds (0: never).
 *                    Its distance is looked at every frame, so one that lies where
 *                    the player starts, respawns or arrives is taken
 *   func_door        (func_door_rotating) an object that slides by x, y, z (turns by
 *                    `angle` around its origin), in its own axes: Open, Close, Toggle,
 *                    USE in its object's zone, OnOpened, OnClosed; it shuts by itself
 *                    after `wait` seconds (0: never). It is only drawn elsewhere: its
 *                    volumes block while it is shut and never move. While somebody
 *                    stands where they are it stops shutting, so that nobody is
 *                    crushed nor shut in. 16 B of heap per door of the scene that has
 *                    the most
 *   game_events      OnActorDied, OnPlayerKill, OnVehicleHit of the whole scene
 *
 * Needs the actors, and the vehicles for vehicle_spawner. A spawner whose pool
 * is full takes the place of an AI actor or vehicle, the farthest from the
 * player, and tries again every frame until there is one. What it spawned goes
 * away with its loadgroup. A game that does not register the set does not link it.
 */
#ifndef E_PLAY_CLASSES_H
#define E_PLAY_CLASSES_H

#include "e_logic.h"
#include "e_play.h"

extern const e_class_set e_play_classes;

/* Actor (npc_spawner) or vehicle (vehicle_spawner) of a spawner, -1: none. */
int e_play_spawned(e_engine *e, int ent);

/* The vehicle_spawner of the current scene that spawned vehicle `vehicle`, -1:
 * none (a car of the traffic). One pass over the entities with a value. */
int e_play_vehicle_owner(e_engine *e, int vehicle);

/* Tells the logic how the player touches the zones this frame (on foot, or the
 * vehicle it drives and its spawner: e_logic_set_activator). Call it before
 * e_logic_update. */
void e_play_set_activator(e_engine *e);

#endif /* E_PLAY_CLASSES_H */
