/*
 * g_cutscene.h - cutscenes in the demo game: what the game does around the
 * engine's cutscene player (e_cutscene_* in e_engine.h, docs/formats.md
 * sections 6 and 8.4).
 *
 * To add a cutscene: write assets/cutscenes/<name>.cutscene.json, regenerate,
 * and call g_cutscene_play(e, DATA_CUTSCENE_<NAME>). To react to its events or
 * to its end, edit g_cut_on_event and g_cut_on_end in g_cutscene.c. The one
 * named by `start.cutscene` in the project file plays when the game starts.
 *
 * While it plays:
 *   - the world stands still: no AI, no movement, no weapon;
 *   - the AI's pedestrians and cars are removed to clear the stage (e_ai_clear;
 *     the spawner brings new ones afterwards); the player leaves its car; the
 *     story characters, parked cars and corpses stay, frozen and drawn;
 *   - the only buttons are E_CUTSCENE_BTN_NEXT (A: past a waiting subtitle) and
 *     E_CUTSCENE_BTN_SKIP (SELECT: skip it all); the HUD is hidden;
 *   - a `player` actor replaces the player's character on screen.
 * When it ends, the player stands where that actor ended, then the remaining
 * events are handled and the follow camera snaps back behind it.
 *
 * File-local names in g_cutscene.c use the g_cut_ prefix.
 */
#ifndef G_CUTSCENE_H
#define G_CUTSCENE_H

#include "e_engine.h"

/* Starts cutscene `id` (DATA_CUTSCENE_*) of the current scene. Returns 0,
 * changing nothing, when the engine refuses it (e_cutscene_play) or the player
 * is dead. Callable from the game's code, not from g_cut_on_event. */
int g_cutscene_play(e_engine *e, int id);

/* g_init's last step: plays the intro, if the data has one. */
void g_cutscene_intro(e_engine *e);

/* Whether g_init plays the intro (DATA_INTRO_CUTSCENE): 1 by default. For
 * tests and benchmarks that start in the game; it survives g_init. */
void g_cutscene_set_intro(int enabled);

/*
 * g_update's first step. While a cutscene is on, runs one frame of it and
 * returns 1: the frame is complete. In the frame it ends, puts the world back,
 * removes the cutscene's buttons from *in and returns 0: the game goes on.
 * Returns 0 and touches nothing without a cutscene.
 */
int g_cutscene_update(e_engine *e, e_input *in, e_fx dt);

#endif /* G_CUTSCENE_H */
