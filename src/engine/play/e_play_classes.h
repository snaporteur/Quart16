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

#endif /* E_PLAY_CLASSES_H */
