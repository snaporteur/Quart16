/*
 * game.h - gameplay: the frame order, the player, the follow camera and the
 * debug overlay (task T8, split into g_* modules by T11).
 *
 * The engine calls g_init and g_update from e_init and e_update (they are also
 * declared in e_engine.h, which is where the engine sees them). Game code uses
 * the g_ prefix and only the public engine API.
 *
 * ---------------------------------------------------------------------------
 * Modules (all in the repository root, built together; see CLAUDE.md)
 * ---------------------------------------------------------------------------
 *   game.c/.h         g_init / g_update, the frame order, the player
 *                     (g_state.player, g_set_player), the follow camera, the
 *                     debug free camera
 *   g_character.c/.h  the generic character, g_intent, the character pool
 *   g_vehicle.c/.h    cars: physics, entering and leaving, the driving camera
 *                     values (T13; a stub until then)
 *   g_ai.c/.h         pedestrian and driver brains, the spawner (T14; a stub
 *                     until then)
 *   g_hud.c/.h        health, weapon and rounds; frame rate and position in
 *                     debug mode
 *   g_cutscene.c/.h   cutscenes: the game's side of e_cutscene_*, the
 *                     reactions to their events
 * Every g_*.c includes game.h, which includes the module headers. Units: see
 * g_character.h (16.16 metres, 65536 = one turn, 0 = north, CCW).
 *
 * File-local (static) names: the unit tests build game.c and every g_*.c as
 * one translation unit (tests/game_unity.h), so static functions and
 * variables must not clash across modules. game.c uses plain g_ names;
 * g_character.c uses g_ch_, g_vehicle.c g_veh_ and g_ai.c g_ai_. The helpers
 * shared by every module are the static inline ones below.
 *
 * ---------------------------------------------------------------------------
 * Frame order (g_update)
 * ---------------------------------------------------------------------------
 *   0. A cutscene (g_cutscene_update): while one plays, it is the whole frame
 *      (the world stands still, only its two buttons act); in the frame it
 *      ends the steps below follow.
 *   1. START toggles the debug free camera.
 *   2. Respawn, then the player controller. In debug mode SELECT respawns
 *      the player at the spawn point (revived if dead, out of its car); in
 *      play mode a player dead for G_PLAYER_RESPAWN_TIME is respawned the
 *      same way (g_character_revive + g_place: full health, weapons and ammo
 *      kept, no corpse left behind). Then the player character's intent =
 *      g_intent_from_input, or a zero intent in debug mode or while dead
 *      (the input is ignored; L/R still orbit the camera).
 *   3. g_ai_update: spawner, then a few brains in round robin write the
 *      intents of the AI characters.
 *   4. Characters on foot, in pool order: g_character_step with their own
 *      intent (a dead one with a zero intent: it only falls), then
 *      G_INTENT_NEXT_WEAPON switches weapons (g_weapon_next), the one-shot
 *      bits (JUMP, USE, NEXT_WEAPON) are cleared, then, if the intent had USE,
 *      g_vehicle_try_enter (so a character that just got in does not leave in
 *      step 5 of the same frame). For the player on foot inside a door zone
 *      (tag `door`, props `to_scene` and `to_spawn`), USE asks for that scene
 *      instead (next_scene), done by g_scene_switch at the end of the frame.
 *   4b. g_weapon_update: cooldowns, shots of the characters with FIRE.
 *   5. Cars, in pool order: g_vehicle_step with the driver's intent (a zero
 *      intent without a driver); the driver's one-shot bits are then cleared.
 *      A car entered in step 4 is stepped in step 5 of the same frame. A car
 *      runs over the living characters on foot it hits fast enough
 *      (crushing, g_vehicle.h) and drives over corpses.
 *   5b. g_characters_tick: the dead_time of every corpse grows by dt.
 *   5c. A scene asked for by a door in step 4: g_scene_switch.
 *   6. Camera: the debug free camera, or the follow camera on the player,
 *      or on the player's car (G_VEH_CAM_* distances) while it drives; on a
 *      dead player it keeps orbiting the body, its focus lowered to
 *      G_CAM_DEAD_FOCUS above the floor.
 *   7. Drawing: g_characters_draw (characters on foot, corpses),
 *      g_vehicle_draw, g_weapon_draw (weapons in hand, impact markers), then
 *      g_hud_draw (the 2D layer, over the 3D image).
 * In debug mode the player (and the car it drives) is frozen: not stepped,
 * still drawn; everything else keeps moving.
 *
 * ---------------------------------------------------------------------------
 * Controls (engine buttons; desktop keys of main.c in brackets, US layout)
 * ---------------------------------------------------------------------------
 * Play mode, on foot:
 *   UP / DOWN    [arrows]     walk forward / backward along the heading
 *   LEFT / RIGHT [arrows]     turn left / right (tank controls)
 *   A            [Z]          run (hold, x1.8)
 *   B            [X]          jump (only on the ground)
 *   Y            [S]          use: get into the car within reach
 *   X            [A]          fire the weapon in hand (hold)
 *   SELECT       [Backspace]  next weapon (hands, pistol, rifle)
 *   L / R        [Q / W]      orbit the camera left / right around the player
 *   START        [Enter]      toggle the debug free camera
 * Play mode, driving (once T13 is in):
 *   UP / DOWN    throttle / brake and reverse
 *   LEFT / RIGHT steer
 *   Y            leave the car
 *   L / R, START as on foot (no shooting from a car)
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
 * g_init with the pools of the modules. g_get_state exposes it for tests and
 * tools; game code outside game.c should treat it as read-only.
 */
#ifndef GAME_H
#define GAME_H

#include "e_engine.h"
#include "g_character.h"
#include "g_vehicle.h"
#include "g_ai.h"
#include "g_weapon.h"
#include "g_hud.h"
#include "g_cutscene.h"

/* The player's box and eye height: every character's (g_character.h). */
#define G_PLAYER_HALF_W   G_CHAR_HALF_W
#define G_PLAYER_HEIGHT   G_CHAR_HEIGHT
#define G_PLAYER_HEAD     G_CHAR_HEAD

/* Follow camera (on foot; G_VEH_CAM_* while driving). */
#define G_CAM_DIST        E_FX_FRAC(9, 2)      /* 4.5 m from the head */
#define G_CAM_ELEV        E_ANGLE_DEG(15)      /* above the head, seen from it */
#define G_CAM_MIN_DIST    E_FX(1)              /* never closer to the head */
#define G_CAM_WALL_MARGIN (E_NEAR + E_FX_FRAC(1, 10)) /* gap kept before a hit */
#define G_CAM_FLOOR_GAP   E_FX_FRAC(3, 10)     /* above the floor under it */
#define G_CAM_ORBIT_RATE  0x5555               /* L/R orbit: 120 deg/s */
#define G_CAM_LOOK_UP     E_FX_FRAC(1, 4)      /* look this far above the head */
/* Focus height above the floor while the player is dead (T16): the body
 * lies flat, so the camera looks down at it instead of at a head. */
#define G_CAM_DEAD_FOCUS  E_FX_FRAC(3, 5)

/* Debug free camera. */
#define G_FLY_SPEED       E_FX(8)
#define G_FLY_TURN_RATE   0x4000               /* 90 deg/s */

/* "Use" (enter / leave a car): a button free in play mode. */
#define G_BTN_USE         E_BTN_Y
/* Weapons (M6): fire while held, switch to the next weapon. */
#define G_BTN_FIRE        E_BTN_X
#define G_BTN_NEXT_WEAPON E_BTN_SELECT

/* A dead player comes back at the spawn point after this long, in seconds
 * of dead_time (game.c, step 2 of the frame order; play mode only). */
#define G_PLAYER_RESPAWN_TIME E_FX(3)

typedef struct g_state {
    /* Player: an index into the character pool (g_character_get). */
    int8_t   player;

    /* Follow camera (smoothed values). */
    uint8_t  cam_snap;      /* 1: next update places the camera without lag */
    e_angle  cam_yaw;       /* lagged heading + orbit offset */
    e_angle  cam_orbit;     /* L/R offset added to the heading */
    e_angle  cam_elev;      /* current elevation of the orbit (signed) */
    e_vec3   cam_focus;     /* lagged head position, the orbit centre */
    e_fx     cam_dist;      /* current distance from the focus */
    e_fx     cam_foot_dist; /* on-foot target distance in this scene: its
                               camera_dist, or G_CAM_DIST */

    /* Scene change asked for during the frame (a door), done at its end. */
    int16_t  next_scene;    /* index into e_game_data.scenes, -1: none */
    int16_t  next_spawn;    /* spawn of that scene */

    /* Debug. */
    uint8_t  debug;         /* 1: free camera */
    uint8_t  cutscene;      /* 1: a cutscene has the screen (g_cutscene.c) */
    uint32_t frames;        /* g_update calls since g_init */
} g_state;

/* Called once at the end of e_init: empties the pools, spawns the player
 * character (persistent) at the spawn point and places the camera. */
void g_init(e_engine *e);

/* Called at every e_update with the same input and time step: runs the frame
 * order above. */
void g_update(e_engine *e, const e_input *in, e_fx dt);

/*
 * Moves the game to scene `scene` (index into e_game_data.scenes, DATA_SCENE_*
 * in data.h), the player at its spawn `spawn` (DATA_SPAWN_<SCENE>_<NAME>):
 * only the player's state goes along (health, weapons and ammo; out of its
 * car first). Every other character, every car, the AI and the impacts are
 * removed, the AI starts again in the new scene and the camera snaps behind
 * the player at the scene's distance. Returns 0 (nothing changes) on an
 * invalid scene or spawn. Not during a frame's character loop: a door asks
 * for it with next_scene, and g_update does it at the end of the frame.
 */
int g_scene_switch(e_engine *e, int scene, int spawn);

/* Puts the player on the floor at (x, z), facing `heading`, standing still
 * (out of its car first), and snaps the camera behind it at the next update
 * (spawn, respawn, tools and tests). See g_character_place for walls. It
 * does not revive a dead player (g_character_revive does). */
void g_place(e_engine *e, e_fx x, e_fx z, e_angle heading);

/*
 * Gives the controls to character `index`: the previous player goes back to
 * its default_ctrl, the new one gets G_CTRL_PLAYER, g_state.player = index,
 * and the camera cuts to it (snap, orbit offset reset). Works for a character
 * on foot or in a car. Returns 1, or 0 (nothing changes) on an invalid or
 * free slot, or a dead character (a corpse cannot be played). A dead player
 * may hand the controls to a living character: its corpse then goes back to
 * its default_ctrl, and the spawner removes it if it may despawn it.
 */
int g_set_player(int index);

/* The player character (never NULL after g_init). */
g_character *g_player(void);

/* The game state (see above). */
g_state *g_get_state(void);

/* ------------------------------------------------------------------------- */
/* Small fixed-point helpers shared by the g_* modules                       */
/* ------------------------------------------------------------------------- */

/* rate * dt for a rate in angle units per second. */
static E_INLINE int32_t g_angle_step(int32_t rate, e_fx dt)
{
    return (int32_t)(((int64_t)rate * dt) >> E_FX_SHIFT);
}

/* Clamps v into [lo, hi]. */
static E_INLINE e_fx g_clamp(e_fx v, e_fx lo, e_fx hi)
{
    return e_fxmin(e_fxmax(v, lo), hi);
}

/* Fraction of the way to cover this update for an exponential lag of rate r:
 * r dt / (1 + r dt), in [0, 1). One division per call. */
static E_INLINE e_fx g_lag(e_fx rate, e_fx dt)
{
    e_fx x = e_fxmul(rate, dt);
    if (x <= 0) {
        return 0;
    }
    return e_fxdiv(x, E_FX_ONE + x);
}

/* a eased towards b by the fraction k. */
static E_INLINE e_fx g_towards(e_fx a, e_fx b, e_fx k)
{
    return a + e_fxmul(b - a, k);
}

/* Eases angle a towards b along the shortest way by the fraction k. */
static E_INLINE e_angle g_angle_towards(e_angle a, e_angle b, e_fx k)
{
    int32_t d = (int16_t)(e_angle)(b - a);
    return (e_angle)(a + (e_angle)(int32_t)(((int64_t)d * k) >> E_FX_SHIFT));
}

#endif /* GAME_H */
