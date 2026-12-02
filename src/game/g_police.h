/*
 * g_police.h - the police: crimes, the wanted level, the officers that come.
 *
 * Crimes add heat (g_police_crimes), which cools by G_POLICE_COOL a second down to the
 * heat of the current level; the heat gives the level (g_police_levels), which
 * says how many officers pursue the player, how many of them may come in a car, and
 * their weapon. They are brought out of view by the engine (e_ai_spawn_walker,
 * e_ai_spawn_driver), from the pools `police` and `police_car`, and told to attack the
 * player (E_AI_ORDER_ATTACK). They carry G_POLICE_ON_DUTY and are persistent.
 *
 * The level falls by one each time no officer has seen the player for
 * G_POLICE_LOSE_TIME; no new one comes once it has not been seen, nor committed a
 * crime, for G_POLICE_SEARCH_TIME. At level 0, when far from the player or dead, an
 * officer goes back to the AI's spawner. The player's death clears the level.
 *
 * Without objects in the pool `police` the level works but nobody comes; without
 * `police_car` they come on foot. In data: player.SetWanted, player.OnWanted0 to
 * OnWanted3 (the level is now that one: a gamestate cannot read the value of an
 * output), the ui value `wanted`.
 */
#ifndef G_POLICE_H
#define G_POLICE_H

#include "e_engine.h"
#include "e_play.h"
#include "g_defs.h"

#define G_POLICE_MAX_LEVEL   3
#define G_POLICE_PERIOD      E_FX_HALF   /* s between two rounds of orders */
#define G_POLICE_SIGHT       E_FX(20)    /* m: how far an officer sees the player */
#define G_POLICE_SEARCH_TIME E_FX(6)
#define G_POLICE_LOSE_TIME   E_FX(12)
#define G_POLICE_DROP_DIST   E_FX(35)    /* m: an officer farther gives up */
#define G_POLICE_COOL        3           /* heat lost a second, down to the level's */

/* e_actor.flags of an officer that pursues the player. */
#define G_POLICE_ON_DUTY 0x20u

enum {
    G_CRIME_SHOT = 0,       /* the player fired */
    G_CRIME_HURT,           /* hurt, killed somebody */
    G_CRIME_KILL,
    G_CRIME_HURT_OFFICER,
    G_CRIME_KILL_OFFICER,
    G_CRIME_STEAL,          /* threw a driver out of its car */
    G_CRIME_COUNT
};

/* Forgets everything (g_init). */
void g_police_reset(void);

/* The player committed a crime, G_CRIME_*. */
void g_police_crime(int crime);

/* From the game's event listener: it finds the crimes and changes flags only. */
void g_police_on_event(e_engine *e, const e_play_event *ev);

/* Once per frame, after e_play_update: the level, the orders, who comes and goes. */
void g_police_update(e_engine *e, e_fx dt);

/* The heat, 0 .. 300 (tests and tuning). */
int  g_police_heat(void);

/* The wanted level, 0 .. G_POLICE_MAX_LEVEL; sets it (clamped). */
int  g_police_wanted(void);
void g_police_set_wanted(int level);

#endif /* G_POLICE_H */
