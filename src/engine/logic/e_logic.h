/*
 * e_logic.h - the logic of a game described by data: entities that send messages
 * to each other, loadgroups and gamestates (docs/logic.md; source formats:
 * docs/formats.md sections 9 and 10).
 *
 *   Entity     an object or a point of a scene with a class. When something
 *              happens to it an OUTPUT fires, and every line of its `outputs` for
 *              it sends an INPUT to another entity, possibly later.
 *   Loadgroup  entities that come and go together. The content stays in flash:
 *              loading only marks them as present and resets them.
 *   Gamestate  a state machine that listens to outputs and sends inputs. A state
 *              can run another machine, which ends with a result: up to
 *              E_MAX_GS_STACKS stacks of machines run side by side.
 *
 * The module depends on the world and the data only: it knows no actor, no
 * vehicle and no camera. Classes that need more come in sets (e_class_set)
 * which the game registers: e_play_classes (e_play_classes.h) for the engine's
 * actors and vehicles, and the game's own. A game that never calls e_logic_init
 * does not link it, and then every entity is simply there.
 *
 * Use:
 *     g_init     e_logic_init(e, &config);       allocates
 *                ... spawn the player ...
 *                e_logic_start(e);               last: everything starts
 *     g_update   e_logic_use(e, pos)             the player pressed "use"
 *                e_logic_update(e, dt, &pos);    after everything moved
 *     scenes     e_logic_scene_entered(e);       after e_set_scene, once the
 *                                                player is in place
 *
 * Messages wait in one queue that only e_logic_update empties, so firing an
 * output is safe anywhere, and inputs may spawn and remove things.
 */
#ifndef E_LOGIC_H
#define E_LOGIC_H

#include "e_engine.h"
#include "e_save.h"

/* A message as a class receives it. */
typedef struct e_ent_msg {
    int32_t param;
    int     input;      /* E_IN_* or DATA_IN_* */
    int     activator;  /* entity that started it all, or -1 */
    int     caller;     /* entity that sent it, or -1 (a gamestate, the game) */
} e_ent_msg;

/* What happens to an entity (e_class_set.event). */
enum {
    E_ENT_EV_ENTER = 0,  /* it is now part of the current scene: scene entered,
                            or loadgroup loaded. Nothing is kept from before but
                            its state bits and value */
    E_ENT_EV_LEAVE = 1,  /* killed, or its loadgroup is unloaded: let go of what
                            it owns. Not sent when the scene changes */
    E_ENT_EV_TOUCH = 2,  /* the player came into its zone */
    E_ENT_EV_UNTOUCH = 3,
    E_ENT_EV_INSIDE = 4, /* every update while inside (after TOUCH too); arg: dt */
    E_ENT_EV_USE = 5     /* "use" pressed inside its zone: return 1 to consume */
};

/* Classes implemented outside of the module. Any function may be NULL. */
typedef struct e_class_set {
    /* From e_logic_init. */
    void (*init)(e_engine *e);
    /* Entity `ent` received a message its class has no built-in answer to.
     * Returns 1 when this set handled it, else the next set is asked. */
    int  (*input)(e_engine *e, int ent, const e_ent_msg *msg);
    /* Something happened to it (E_ENT_EV_*); 1 when handled. */
    int  (*event)(e_engine *e, int ent, int event, int32_t arg);
    /* Every e_logic_update with dt > 0, before the messages. */
    void (*update)(e_engine *e, e_fx dt);
} e_class_set;

/* What happens to a gamestate (e_logic_config.on_state). */
enum {
    E_GS_EV_ENTER = 0,    /* stack `stack` entered state `arg` (index into
                             e_logic_data.states); the enter actions come after */
    E_GS_EV_FINISH = 1,   /* a machine of the stack ended with result bit `arg` */
    E_GS_EV_SNAPSHOT = 2, /* keep what the game needs to come back here */
    E_GS_EV_RESTORE = 3   /* come back there; `arg` is 0 when there was no
                             snapshot (the machine starts again) */
};

typedef struct e_logic_config {
    const e_class_set *const *sets;  /* asked in order */
    int nsets;
    /* May be NULL. It must not start machines or update the module. */
    void (*on_state)(e_engine *e, int event, int stack, int machine, int arg);
} e_logic_config;

/* Allocates the module (persistent arena, only in g_init). Returns 0 when the
 * game data has no logic (every other function then does nothing). */
int e_logic_init(e_engine *e, const e_logic_config *cfg);

/* Puts everything in its initial state, enters the current scene and starts the
 * project's gamestates. Call it at the end of g_init (or for a new game). */
void e_logic_start(e_engine *e);

/*
 * One frame, after everything moved: the touched zones (those whose filter
 * lets the activator in, e_logic_set_activator), the timers, the sets,
 * the delays, the states' clocks, then the messages that are due. `player` is
 * the point that touches the zones (e.g. 1 m above the feet), NULL: the zones
 * are left as they are. dt = 0 only delivers what is already due (while a
 * cutscene has the screen).
 */
void e_logic_update(e_engine *e, e_fx dt, const e_vec3 *player);

/* What the key `activator` of trigger_multiple and trigger_once accepts (the
 * enum `activator` of the engine's classes.json): the player in any way, on
 * foot only, or driving a vehicle. Their key `vehicle` (an entity, a
 * vehicle_spawner; -1: any) also requires the vehicle that spawner made. */
enum { E_ACTIVATOR_PLAYER = 0, E_ACTIVATOR_ON_FOOT = 1, E_ACTIVATOR_IN_VEHICLE = 2 };

/* How the player touches the zones from the next e_logic_update on: on foot
 * (in_vehicle 0) or driving; `vehicle_ent` is the entity that spawned the
 * vehicle it drives, -1 for none (on foot, or a car of the traffic). The game
 * calls it every frame before e_logic_update (g_logic.c, with
 * e_play_vehicle_owner); until then the player is on foot. */
void e_logic_set_activator(e_engine *e, int in_vehicle, int vehicle_ent);

/* After e_set_scene: entities flagged `reset` start again, the others keep their
 * state, and the zones the player arrives in are not triggered. */
void e_logic_scene_entered(e_engine *e);

/* The player was moved without walking (respawn, teleport): the zones it lands
 * in are not triggered. */
void e_logic_teleported(e_engine *e);

/* "Use" was pressed at `pos`: 1 when an enabled entity whose zone contains it
 * took it. */
int e_logic_use(e_engine *e, e_vec3 pos);

/* Fires an output of entity `ent`, with its value. `activator` may be -1. */
void e_logic_fire(e_engine *e, int ent, int output, int32_t value, int activator);

/* Sends an input to an entity, `delay` seconds from now. */
void e_logic_send(e_engine *e, int ent, int input, int32_t param, e_fx delay);

/* Loads, unloads a loadgroup (DATA_GROUP_<SCENE>_<NAME>); nothing when it already is. */
void e_logic_load_group(e_engine *e, int group);
void e_logic_unload_group(e_engine *e, int group);
int  e_logic_group_loaded(e_engine *e, int group);

/* ---- Reading and writing entities ---------------------------------------- */

/* State bits of an entity, with the E_ENTS_* of e_world.h. */
#define E_ENTS_DISABLED 0x10u
#define E_ENTS_TOUCHED  0x20u /* the player is inside its zone */
#define E_ENTS_ON       0x40u /* class: timer running, branch true, spawner on */
#define E_ENTS_SPENT    0x80u /* class: button used, spawner's actor dead */

/* The data of the current game, NULL when the module is not started. */
const e_logic_data *e_logic_get_data(e_engine *e);

/* E_ENTS_* of entity `ent`. */
unsigned e_logic_state(e_engine *e, int ent);
void e_logic_set_state(e_engine *e, int ent, unsigned clear, unsigned set);

/* Key `key` of entity `ent` (E_KEY_*, DATA_KEY_<CLASS>_<NAME>). */
int32_t e_logic_key(e_engine *e, int ent, int key);

/* The value of an entity whose class has one, else NULL. */
int32_t *e_logic_value(e_engine *e, int ent);

/* Is it enabled, loaded, not killed and in the current scene (or in none)? */
int e_logic_live(e_engine *e, int ent);

/* ---- Gamestates ----------------------------------------------------------- */

/* The current machine and state of a stack (0 .. E_MAX_GS_STACKS - 1; the
 * project's `gamestates` order), or -1. */
int e_logic_machine(e_engine *e, int stack);
int e_logic_machine_state(e_engine *e, int stack);

/* Value of key DATA_STATE_<NAME> in the `data` of the current state, else of its
 * machine: 1 and *value, or 0. */
int e_logic_state_data(e_engine *e, int stack, int key, int32_t *value);

/* A shared flag (DATA_FLAG_<NAME>), and whether a machine once ended with a
 * result (DATA_RESULT_<MACHINE>_<NAME>). */
int  e_logic_flag(e_engine *e, int flag);
void e_logic_set_flag(e_engine *e, int flag, int value);
int  e_logic_result(e_engine *e, int result);

/* A variable (absolute: DATA_VAR_<MACHINE>_<NAME>), for tests and tools. */
int32_t e_logic_var(e_engine *e, int var);

/* Messages lost because the queue was full (E_LOGIC_QUEUE): it should stay 0. */
uint32_t e_logic_dropped(e_engine *e);

/* ---- Saving --------------------------------------------------------------- */

/*
 * The logic's part of a saved game (e_save.h): the running gamestates (states
 * and their time, snapshots), variables, flags, results, the loadgroups, the
 * state bits and values of every entity, the messages waiting (e_logic_save.c).
 * Taking it does not run anything: no state is entered, no output fires, and
 * the zones the player stands in are not touched until it moves. The game then
 * enters the scene (e_logic_scene_entered), which restarts what a scene change
 * restarts. About 1.6 KB plus the entities' and variables' share; nothing
 * without logic.
 */
extern const e_save_part e_logic_save_part;

#endif /* E_LOGIC_H */
