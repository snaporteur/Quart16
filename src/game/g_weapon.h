/*
 * g_weapon.h - weapons: the pool `weapon` of the project (a pistol and a rifle
 * in the demo), hitscan, with a soft auto-aim like GTA III on a calculator
 * keypad.
 *
 * ---------------------------------------------------------------------------
 * Model
 * ---------------------------------------------------------------------------
 * - The weapons are data: the objects of the pool `weapon` of project.json,
 *   each with a profile `<name>.weapon.json` (damage, period, max_ammo, range,
 *   aim_cone, text, impact; docs/formats.md §3.2). A weapon is numbered by its
 *   place in the pool from 1 (g_weapon_count() of them, at most G_MAX_WEAPONS);
 *   0 (G_WPN_NONE) is bare hands. The keys `weapon` of item_pickup and
 *   npc_spawner name an object of the pool (type `pool:weapon`), the input
 *   SelectWeapon takes its number, and the police arm with the roles
 *   `police_weapon` and `police_heavy_weapon` (g_weapon_of_prefab).
 * - What each character carries is kept here, one g_arms per slot of the
 *   engine's actor pool: the weapon in hand (G_WPN_NONE = bare hands, which do
 *   nothing) and rounds in ammo[w - 1] (0 = not held). A fresh character
 *   has empty hands (g_weapon_on_event). There is no reload: a shot takes one
 *   round; at 0 rounds the weapon is empty and G_INTENT_NEXT_WEAPON skips it.
 * - Fire: while a character on foot and alive has G_INTENT_FIRE, its weapon
 *   shoots once every def->period (fire_cd counts down in G_WPN_TICK units).
 *   A character in a car never shoots.
 * - Hitscan: the shot leaves the shooter's chest (G_WPN_MUZZLE_Y above the
 *   feet) along its heading. Auto-aim: the target is the nearest living
 *   character within def->range whose bearing is within def->aim_cone of the
 *   heading and that the grid does not hide (e_world_raycast from muzzle to
 *   its chest); the shooter does not need to face it exactly. Without a
 *   target, the shot flies straight and stops at the first wall
 *   (e_world_raycast) or at def->range.
 * - A hit takes def->damage from the target (e_actor_damage, attacker =
 *   shooter). Characters in cars cannot be hit. Every shot alarms the
 *   pedestrians around the shooter (e_ai_alert, G_WPN_ALARM_RADIUS).
 * - Characters the AI makes attack (e_ai_order, E_AI_ORDER_ATTACK) use the same
 *   weapons: g_weapon_reach is the engine's attack_range. They only hit who they
 *   attack, and are handicapped: G_WPN_NPC_DAMAGE, G_WPN_NPC_PERIOD. The keys
 *   `weapon` and `ammo` of an npc_spawner arm its character (g_weapon_on_event).
 * - Feedback (no animation): the weapon's object is drawn in the player's hand;
 *   each shot leaves an impact marker (the profile's `impact`, else the role
 *   `impact`) at the hit point
 *   for G_WPN_IMPACT_TIME, at most G_WPN_MAX_IMPACTS at once (oldest
 *   replaced): on the chest of a character hit (on the shooter's side of its
 *   body), just in front of a wall hit; a shot that reaches def->range
 *   leaves none.
 * - Timing: g_weapon_update converts dt into G_WPN_TICK units and carries
 *   the remainder to the next frame, and a cooldown that ends inside a frame
 *   credits the extra ticks to the next one, so the fire rates are exact on
 *   average at any frame rate (at most one shot per character per frame).
 *
 * Fixed point everywhere (no float), static state only, no heap. File-local
 * names in g_weapon.c use the g_wpn_ prefix (tests build every module as one
 * unit).
 */
#ifndef G_WEAPON_H
#define G_WEAPON_H

#include "e_engine.h"
#include "e_play.h"
#include "g_defs.h"

/* g_arms.weapon of bare hands; the weapons of the pool are 1 .. g_weapon_count(). */
#define G_WPN_NONE 0

/* Most weapons in the pool `weapon` (the compiler refuses more: MAX_WEAPONS of
 * workflow/formats/src/profile.rs). Each costs every character 2 bytes of
 * g_arms. */
#define G_MAX_WEAPONS 8

/* Cooldown unit of g_arms.fire_cd: 1/64 s. */
#define G_WPN_TICK_HZ       64

/* Height of the muzzle and of the aimed chest above the feet. */
#define G_WPN_MUZZLE_Y      E_FX_FRAC(13, 10)

/* Pedestrians within this distance of a shot flee (e_ai_alert). */
#define G_WPN_ALARM_RADIUS  E_FX(15)

/* Impact markers: how many at once and how long each stays. */
#define G_WPN_MAX_IMPACTS   4
#define G_WPN_IMPACT_TIME   E_FX_FRAC(1, 8)

/* What an attacker of the AI does with a weapon, against the player's: its damage is
 * divided, the time between its shots multiplied (the product fits fire_cd). */
#define G_WPN_NPC_DAMAGE 3
#define G_WPN_NPC_PERIOD 2

/* One weapon's characteristics: its object of the pool and its profile (a
 * const table in g_weapon.c, built from data.h). */
typedef struct g_weapon_def {
    uint8_t  damage;     /* health taken per hit (G_CHAR_MAX_HEALTH = 100) */
    uint8_t  period;     /* G_WPN_TICK units between two shots, 1 .. 127 */
    uint16_t max_ammo;   /* most rounds a character can carry, >= 1 */
    e_fx     range;      /* metres, at most 32 */
    e_angle  aim_cone;   /* half-angle of the auto-aim cone */
    uint16_t prefab;     /* drawn in hand: its object in the pool */
    uint16_t impact;     /* left where a shot hits, E_NO_PREFAB: none */
    int16_t  text;       /* DATA_TEXT_* that names it, -1: none */
} g_weapon_def;

/* What one character carries: 2 + 2 x G_MAX_WEAPONS bytes. */
typedef struct g_arms {
    uint8_t  weapon;     /* the weapon in hand, 0 .. g_weapon_count() */
    uint8_t  fire_cd;    /* cooldown before the next shot, in G_WPN_TICK units */
    uint16_t ammo[G_MAX_WEAPONS]; /* rounds of weapon w at [w - 1]; 0 = not held */
} g_arms;

/* How many weapons the data has (the pool `weapon`), 0 .. G_MAX_WEAPONS. */
int g_weapon_count(void);

/* The definition of weapon `w` (1 .. g_weapon_count()), or NULL. */
const g_weapon_def *g_weapon_get_def(int w);

/* The weapon whose object is `prefab` (a DATA_OBJECT_<ROLE>), or G_WPN_NONE. */
int g_weapon_of_prefab(uint16_t prefab);

/* What the character in actor slot `actor` carries, or NULL out of range. */
g_arms *g_weapon_arms(int actor);

/* Clears the impact markers (g_init, scene changes). */
void g_weapons_reset(void);

/* Keeps the arms with the characters (game.c's event listener): empty hands in
 * a slot that gets a new character, the weapon of the npc_spawner that brought it or of
 * the item_pickup it took, a ready weapon after a revival. */
void g_weapon_on_event(e_engine *e, const e_play_event *ev);

/* How far character `actor` reaches with the weapon in its hand, 0 without one or
 * without rounds (e_ai_config.attack_range). */
e_fx g_weapon_reach(e_engine *e, int actor);

/* Gives `rounds` of weapon `w` to character `actor` (clamped to max_ammo) and
 * puts it in hand if it holds nothing. Ignored on an invalid slot or weapon. */
void g_weapon_give(int actor, int w, int rounds);

/* Switches the character's weapon in hand to the next one with rounds, cycling
 * through G_WPN_NONE; stays on G_WPN_NONE when it holds nothing. */
void g_weapon_next(int actor);

/* Puts weapon `w` (0 .. g_weapon_count()) in hand, if it is held (bare hands
 * always are). */
void g_weapon_select(int actor, int w);

/*
 * Once per frame, after the characters moved (game.h frame order): for every
 * living character on foot, counts fire_cd down and shoots while
 * G_INTENT_FIRE is set (see the model above); ages the impact markers.
 * (G_INTENT_NEXT_WEAPON is one-shot: game.c applies it with g_weapon_next as
 * each character moves, before the engine clears the one-shot bits.)
 */
void g_weapon_update(e_engine *e, e_fx dt);

/*
 * Fires one shot of character `shooter`'s current weapon now, ignoring the
 * cooldown (tests, scripts): takes a round, resolves the hit, leaves an
 * impact, alarms pedestrians. Returns the index of the character hit, -1 for
 * a miss, -2 when it cannot shoot (no weapon, no round, dead, in a car).
 */
int g_weapon_fire(e_engine *e, int shooter);

/* Queues the weapon in the hand of every living character on foot that holds
 * one, and the impact markers (e_draw_prefab). */
void g_weapon_draw(e_engine *e);

/* ------------------------------------------------------------------------- */
/* Inspection: tests, tools                                                  */
/* ------------------------------------------------------------------------- */

/*
 * Where the weapon prefab of character `ch` is drawn (its pivot, the grip):
 * 0.3 m to the right of the body centre, 0.25 m forward, G_WPN_MUZZLE_Y above
 * the feet, all turned by ch->heading (right of heading 0 = +X, east). Called
 * by g_weapon_draw; tests check the side.
 */
e_vec3 g_weapon_hand_pos(const e_actor *ch);

/*
 * Impact marker slot `i` (0 .. G_WPN_MAX_IMPACTS - 1): returns 1 and stores
 * its world position in *pos (when not NULL) while it is shown, 0 for a free
 * or expired slot. Read-only view of g_weapon.c's ring, for tests and tools.
 */
int g_weapon_impact(int i, e_vec3 *pos);

#endif /* G_WEAPON_H */
