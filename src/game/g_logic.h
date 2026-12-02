/*
 * g_logic.h - the demo game's side of the entities and gamestates (e_logic.h):
 * the classes of projects/<game>/classes.json, what the player touches and uses, the
 * objective and the messages on screen. With data that has no entity nothing
 * here does anything.
 *
 * Classes: trigger_changescene (a door with `use`, else by walking in),
 * point_changescene (the same, when it is told to; OnArrive once there),
 * trigger_teleport (to an entity), point_cutscene, cutscene_event, game_text,
 * and the player's GiveAmmo (rounds of the first weapon of the pool),
 * SelectWeapon (the number of a weapon in the pool, 0: hands), saving
 * (SaveGame, LoadGame: g_save.c), SetWanted and ToggleFarView.
 * The game's keys: `weapon` and `ammo` of npc_spawner and item_pickup (g_weapon.c),
 * `health` of item_pickup.
 * State data: `objective` (a text) and `marker` (an entity: its distance shows).
 */
#ifndef G_LOGIC_H
#define G_LOGIC_H

#include "e_logic.h"

/* g_init: allocates (before the player is spawned), then starts (last). */
void g_logic_init(e_engine *e);
void g_logic_start(e_engine *e);

/* What happened to the characters (game.c's event listener): the health an item_pickup
 * gives. */
void g_logic_on_event(e_engine *e, const e_play_event *ev);

/* After e_play_update: the messages, then what they asked of the game (a
 * teleport, a cutscene; a scene change is left in g_state.next_scene). */
void g_logic_update(e_engine *e, e_fx dt);

/* After the scene change that g_logic_update left in g_state.next_scene: the
 * point_changescene that asked for it, if one did, fires OnArrive, and what
 * answers happens at once. */
void g_logic_arrived(e_engine *e);

/* The player pressed USE on foot: 1 when an entity took it. */
int g_logic_use(e_engine *e, const e_actor *player);

/* From g_cutscene.c: an event of the running cutscene, and its end. */
void g_logic_cutscene_event(e_engine *e, int event);
void g_logic_cutscene_end(e_engine *e, int cutscene);

/* The place the gamestates' snapshot keeps (g_save.c), and the game's side
 * of a loaded game: that place, nothing asked, no message on screen. */
void g_logic_snapshot(e_fx pos[3], e_angle *yaw, int *scene);
void g_logic_loaded(const e_fx snap[3], e_angle snap_yaw, int snap_scene);

/* The objective and the current message, as texts of the project, -1: none;
 * *metres gets the distance to the marker, -1 without one in this scene. */
int g_logic_objective(e_engine *e, int *metres);
int g_logic_message(e_engine *e);

#endif /* G_LOGIC_H */
