/*
 * game.h - the demo game: its frame, the player, the controls, the doors and
 * the cameras. The characters, cars, AI and cameras themselves are the engine's
 * gameplay modules (e_play.h); g_defs.h describes the demo's own to them.
 *
 * The engine calls g_init and g_update from e_init and e_update (they are also
 * declared in e_engine.h, which is where the engine sees them). Game code uses
 * the g_ prefix and the engine's headers.
 *
 * ---------------------------------------------------------------------------
 * Modules (src/game, built together)
 * ---------------------------------------------------------------------------
 *   game.c/.h         g_init / g_update, the player and its controls
 *                     (g_intent_from_input, g_set_player), respawn, doors and
 *                     scene switching, the camera
 *   g_defs.c/.h       character and car types, pool sizes, AI, traffic and
 *                     camera settings, the game's intent bits
 *   g_weapon.c/.h     what each character carries, pistol and rifle
 *   g_hud.c/.h        the values of the panels (health, rounds...); frame rate and
 *                     position in debug mode
 *   g_cutscene.c/.h   cutscenes: the game's side of e_cutscene_*, the
 *                     reactions to their events
 *   g_logic.c/.h      the game's entity classes, the objective (e_logic.h)
 *   g_police.c/.h     crimes, the wanted level, the officers
 *   g_save.c/.h       saving and loading (the engine's e_save.h)
 * Every g_*.c may include game.h, which includes the module headers.
 *
 * File-local (static) names: the unit tests build game.c and every g_*.c as one
 * translation unit (tests/game_unity.h), so static functions and variables must
 * not clash across modules. game.c uses plain g_ names, the other modules a
 * prefix of their own (g_wpn_, g_hud_, g_cut_).
 *
 * ---------------------------------------------------------------------------
 * Frame order (g_update)
 * ---------------------------------------------------------------------------
 *   0. A cutscene (g_cutscene_update): while one plays, it is the whole frame
 *      (the world stands still, only its two buttons act); in the frame it
 *      ends the steps below follow.
 *   1. The menus (e_ui_update, e_ui.h): what a menu takes is removed from the
 *      input; under one that pauses the game, steps 2 and 3 are skipped and the
 *      rest runs with dt = 0. Then START toggles the debug free camera.
 *   2. Respawn, then the player controller. In debug mode SELECT respawns the
 *      player at the spawn point (revived if dead, out of its car); in play
 *      mode a player dead for G_PLAYER_RESPAWN_TIME is respawned the same way
 *      (e_actor_revive + g_place: full health, weapons and ammo kept, no corpse
 *      left behind). Then the player's intent = g_intent_from_input, or a zero
 *      intent in debug mode or while dead (the input is ignored; L/R still
 *      orbit the camera).
 *   3. e_play_update (e_play.h): the AI, the characters on foot, then the cars.
 *      The game's part, through its hooks: after each living character on foot
 *      has moved, G_INTENT_NEXT_WEAPON switches weapons (g_weapon_next), and
 *      the player's USE goes to the entity it stands in (a door, a button)
 *      instead of entering a car;
 *      once they all moved, g_weapon_update: cooldowns and shots. Then
 *      g_police_update: the wanted level, the officers that come and go.
 *   4. The entities and the gamestates: g_logic_update. The flow of the game (title,
 *      intro, missions) is theirs, not this code's.
 *   5. A scene asked for (next_scene): g_scene_switch, g_logic_arrived.
 *   6. Camera: the debug free camera, or the follow camera on the player, or on
 *      the player's car while it drives; on a dead player it keeps orbiting the
 *      body, its focus lowered to G_CAM_DEAD_FOCUS above the floor.
 *   7. Drawing: e_play_draw (characters on foot, corpses, cars), g_weapon_draw
 *      (weapons in hand, impact markers), then g_hud_draw (the panels and the
 *      debug values, over the 3D image).
 * In debug mode the player (and the car it drives) is frozen: not moved, still
 * drawn; everything else keeps moving.
 *
 * ---------------------------------------------------------------------------
 * Controls (engine buttons; desktop keys of main.c in brackets, US layout)
 * ---------------------------------------------------------------------------
 * Play mode, on foot:
 *   UP / DOWN    [arrows]     walk forward / backward along the heading
 *   LEFT / RIGHT [arrows]     turn left / right (tank controls)
 *   A            [Z]          run (hold, x1.8)
 *   B            [X]          jump (only on the ground)
 *   Y            [S]          use: get into the car within reach, or take the
 *                             door
 *   X            [A]          fire the weapon in hand (hold)
 *   SELECT       [Backspace]  the weapon menu (projects/<game>/ui/weapons.ui.json); without a
 *                             panel that SELECT opens: next weapon
 *   L / R        [Q / W]      orbit the camera left / right around the player
 *   START        [Enter]      toggle the debug free camera
 * Play mode, driving:
 *   UP / DOWN    throttle / brake and reverse
 *   LEFT / RIGHT steer
 *   Y            leave the car
 *   L / R, START as on foot (no shooting from a car)
 * Menu (title, weapons...):
 *   arrows       move the focus
 *   A            [Z]          press the button
 *   B            [X]          cancel (close the weapon menu)
 * Cutscene:
 *   A            [Z]          go on after a waiting subtitle
 *   SELECT       [Backspace]  skip the cutscene
 * Debug free camera (the player is frozen but still drawn):
 *   UP / DOWN    fly forward / backward along the view direction
 *   LEFT / RIGHT turn the camera
 *   L / R        strafe left / right
 *   A / B        rise / sink
 *   X / Y        [A / S]  pitch up / down
 *   SELECT       respawn the player at the spawn point (revives it if dead)
 *   START        back to play mode (the follow camera snaps behind the player)
 *
 * ---------------------------------------------------------------------------
 * State
 * ---------------------------------------------------------------------------
 * The game state is a single static g_state in game.c (no heap use), reset by
 * g_init. g_get_state exposes it for tests and tools; game code outside game.c
 * should treat it as read-only. The characters and cars live in the engine's
 * pools, the player is e_actors_player.
 */
#ifndef GAME_H
#define GAME_H

#include "e_engine.h"
#include "e_play.h"
#include "g_defs.h"
#include "g_weapon.h"
#include "g_hud.h"
#include "g_cutscene.h"
#include "g_logic.h"
#include "g_police.h"
#include "g_save.h"

/* "Use" (enter / leave a car, take a door): a button free in play mode. */
#define G_BTN_USE         E_BTN_Y
/* Weapons: fire while held, switch to the next weapon. */
#define G_BTN_FIRE        E_BTN_X
#define G_BTN_NEXT_WEAPON E_BTN_SELECT

/* A dead player comes back at the spawn point after this long, in seconds of
 * dead_time (game.c, step 2 of the frame order; play mode only). */
#define G_PLAYER_RESPAWN_TIME E_FX(3)

typedef struct g_state {
    /* The follow camera; cam.full_dist is the distance on foot in this scene:
     * its camera_dist, or G_CAM_DIST. */
    e_follow_cam cam;

    /* Scene change asked for during the frame (a door), done at its end. */
    int16_t  next_scene;    /* index into e_game_data.scenes, -1: none */
    int16_t  next_spawn;    /* spawn of that scene */

    /* Debug. */
    uint8_t  debug;         /* 1: free camera */
    uint8_t  cutscene;      /* 1: a cutscene has the screen (g_cutscene.c) */
    uint32_t frames;        /* g_update calls since g_init */
} g_state;

/* Called once at the end of e_init: starts the engine's gameplay modules,
 * spawns the player character (persistent) at the spawn point and places the
 * camera. */
void g_init(e_engine *e);

/* Called at every e_update with the same input and time step: runs the frame
 * order above. */
void g_update(e_engine *e, const e_input *in, e_fx dt);

/*
 * The player controller: UP / DOWN move +1 / -1, LEFT / RIGHT turn +1 / -1,
 * A held = RUN, B pressed = JUMP, G_BTN_USE pressed = USE, G_BTN_FIRE held =
 * FIRE, G_BTN_NEXT_WEAPON pressed = NEXT_WEAPON.
 */
e_intent g_intent_from_input(const e_input *in);

/*
 * Moves the game to scene `scene` (index into e_game_data.scenes, DATA_SCENE_*
 * in data.h), the player at its spawn `spawn` (DATA_SPAWN_<SCENE>_<NAME>):
 * only the player's state goes along (health, weapons and ammo; out of its car
 * first). Every other character, every car, the AI and the impacts are removed,
 * the AI starts again in the new scene and the camera snaps behind the player
 * at the scene's distance. Returns 0 (nothing changes) on an invalid scene or
 * spawn. Not during the characters' moves: a door asks for it with next_scene,
 * and g_update does it after e_play_update.
 */
int g_scene_switch(e_engine *e, int scene, int spawn);

/* Puts the player on the floor at (x, z), facing `heading`, standing still (out
 * of its car first), and snaps the camera behind it at the next update (spawn,
 * respawn, tools and tests). See e_actor_place for walls. It does not revive a
 * dead player (e_actor_revive does). */
void g_place(e_engine *e, e_fx x, e_fx z, e_angle heading);

/*
 * Gives the controls to character `index` (e_actor_set_player) and cuts the
 * camera to it (snap, orbit offset reset). Returns 1, or 0 (nothing changes) on
 * an invalid or free slot, or a dead character.
 */
int g_set_player(int index);

/* The player character (never NULL after g_init), and its index. */
e_actor *g_player(void);
int g_player_index(void);

/* The game state (see above). */
g_state *g_get_state(void);

#endif /* GAME_H */
