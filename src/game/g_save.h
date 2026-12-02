/*
 * g_save.h - saving and loading the demo game (the engine's e_save.h).
 *
 * What is saved: the logic (gamestates, their variables, flags and results,
 * the state of every entity: e_logic_save_part), the overlays shown
 * (e_ui_save_part), and the game's part, here: the scene, where the player
 * stands (or the car it drives) and its heading, its health, its weapons and
 * rounds, and the place the gamestates' snapshot keeps (g_logic.c).
 *
 * What is not: the other characters, the cars, the AI, the police (the wanted
 * level is 0 again), the impacts, the camera's orbit, an open menu.
 *
 * Loading enters the saved scene as a scene change does (g_scene_switch: the
 * spawners bring their actors and cars back, logic_auto fires OnMapSpawn, the
 * entities flagged `reset` start again), with the logic as it was saved, then
 * puts the player at its place, out of any car. The gamestates are not entered
 * again: no `enter` action runs, their time goes on.
 *
 * The player's inputs SaveGame and LoadGame ask for it; it happens after the logic of
 * the frame (game.c, step 5), then the player fires OnGameSaved or OnSaveFailed
 * (dead, or the platform could not store it), OnGameLoaded or OnLoadFailed (no
 * save, or one of other data or damaged). The ui value `save` is 1 while a
 * valid save is stored (title: "Continuer").
 *
 * RAM: 4 bytes of state; the blob (about 2 KB for the demo) is built in the
 * frame arena for the time of the call.
 */
#ifndef G_SAVE_H
#define G_SAVE_H

#include "e_engine.h"
#include "e_save.h"

/* g_init: nothing asked, whether a save exists is not known yet. */
void g_save_reset(void);

/* The inputs SaveGame (load = 0) and LoadGame (load = 1) of the player (g_logic.c). */
void g_save_ask(int load);

/* After the logic and the scene change of the frame: does what was asked, and
 * finds out once whether a save exists. */
void g_save_update(e_engine *e);

/* 1 while a valid save is stored, 0 without, -1 before the first update. */
int g_save_exists(void);

/* What the demo saves, for tests and tools. */
extern const e_save_config g_save_config;

#endif /* G_SAVE_H */
