/*
 * e_actor.h - actors: the characters of a game world (the player, pedestrians,
 * story characters, creatures), all moved by one function from an intent,
 * whatever produced it. Their pool, movement, health, death and drawing.
 *
 * ("Actor" because e_character, e_assets.h, is the limbed model of a prefab.)
 *
 * Units: positions and distances in e_fx 16.16 metres on the world axes of
 * e_world.h (X east, Y up, Z south); angles e_angle, 65536 = one turn, 0 =
 * north (-Z), counter-clockwise seen from above; speeds e_fx metres per second;
 * dt e_fx seconds.
 *
 * ---------------------------------------------------------------------------
 * Using the module
 * ---------------------------------------------------------------------------
 *     static const e_actor_type types[] = { { .prefab = ..., ... } };
 *     static const e_actors_config actors = { types, 1, 12, 0 };
 *
 *     void g_init(e_engine *e)
 *     {
 *         e_actors_init(e, &actors);
 *         i = e_actor_spawn(e, 0, x, z, yaw, E_CTRL_NONE, E_ACTOR_PERSISTENT);
 *         e_actor_set_player(e, i);
 *     }
 * Then every frame: write the intents, call e_play_update and e_play_draw
 * (e_play.h, which documents the frame order and a complete small game).
 *
 * ---------------------------------------------------------------------------
 * Ownership
 * ---------------------------------------------------------------------------
 * The pool is allocated from the persistent arena of the engine heap by
 * e_actors_init, with the capacity the game chooses. Slots are addressed by
 * index (0 .. capacity - 1), valid until e_actor_remove or e_actors_reset:
 * store indices, never pointers across frames. A game keeps its own per-actor
 * data (inventory, weapons, mission state) in its own arrays indexed by slot,
 * and learns of spawns, removals, damage, death and revival from the events of
 * e_play.h. Who writes what:
 *   - this module: the pool, spawn and remove, the body, heading and speed
 *     (e_actor_step), health and death, anim_time;
 *   - the game: the intent of the player (its button mapping) and of
 *     E_CTRL_SCRIPT actors; the flags E_ACTOR_GAME_FLAGS;
 *   - the AI (e_ai.h): the intent and the brain of E_CTRL_AI actors;
 *   - the vehicles (e_vehicle.h): E_ACTOR_IN_VEHICLE and `vehicle` (entering and
 *     leaving), and the body of an actor sitting in a vehicle.
 *
 * ---------------------------------------------------------------------------
 * Intents
 * ---------------------------------------------------------------------------
 * A controller fills `actor->intent` (a player controller every frame, an AI
 * brain a few times per second); e_play_update applies it every frame with
 * e_actor_step (on foot) or e_vehicle_step (driving). `move`, `turn` and the
 * level bits (E_INTENT_RUN) hold until the controller changes them; the
 * one-shot bits (E_INTENT_JUMP, E_INTENT_USE, and those a game declares in
 * e_actors_config.oneshot) are cleared once a frame has applied them, so a
 * brain that sets them once acts once.
 */
#ifndef E_ACTOR_H
#define E_ACTOR_H

#include "e_engine.h"

/* "No prefab": e_actor_type.corpse_prefab of actors whose dead are not drawn. */
#define E_NO_PREFAB 0xFFFFu

/* ------------------------------------------------------------------------- */
/* Intent                                                                    */
/* ------------------------------------------------------------------------- */

/* e_intent.buttons. The low byte is the engine's, the high byte the game's. */
#define E_INTENT_RUN      0x0001u  /* level: run (x run_factor) while set */
#define E_INTENT_JUMP     0x0002u  /* one-shot: jump if on the ground */
#define E_INTENT_USE      0x0004u  /* one-shot: use: enter the vehicle within
                                      reach, leave the vehicle (a game may
                                      handle it first, e_play_hooks) */
/* Bit n (0..7) for the game's own actions (fire, attack, talk...): the engine
 * keeps and clears them (see e_actors_config.oneshot) but never reads them. */
#define E_INTENT_GAME(n)  ((uint16_t)(0x0100u << (n)))
/* The engine's one-shot bits. */
#define E_INTENT_ONESHOT  (E_INTENT_JUMP | E_INTENT_USE)

/*
 * What a controller wants an actor (or the vehicle it drives) to do this frame.
 * The same struct drives an actor on foot and a vehicle:
 *                 on foot (e_actor_step)          driving (e_vehicle_step)
 *   move  -1..1   walk forward (+) / backward (-)  throttle (+) / brake, reverse (-)
 *   turn  -1..1   turn left (+, CCW) / right (-)   steer left (+) / right (-)
 *   RUN           run                              (unused)
 *   JUMP          jump                             (unused)
 *   USE           enter the vehicle within reach   leave the vehicle
 * move and turn are e_fx in [-E_FX_ONE, E_FX_ONE]; values outside are clamped.
 * A digital controller produces -1, 0 and +1; a brain may use anything in
 * between (half speed, a gentle turn). All zero: stand still.
 */
typedef struct e_intent {
    e_fx     move;
    e_fx     turn;
    uint16_t buttons;   /* E_INTENT_* bits */
    uint16_t pad;       /* 0 */
} e_intent;

/* ------------------------------------------------------------------------- */
/* Types                                                                     */
/* ------------------------------------------------------------------------- */

/*
 * A kind of actor: a const struct of the game's, in a table the module reads in
 * place. Several actors share a type; each has its type's index in
 * e_actor.type.
 */
typedef struct e_actor_type {
    uint16_t prefab;         /* index into e_game_data.prefabs, drawn at the
                                feet and turned by the heading; copied into
                                e_actor.prefab at spawn */
    uint16_t corpse_prefab;  /* drawn for a dead actor: its pivot at the feet
                                end, the head towards -Z; E_NO_PREFAB: a dead
                                actor is not drawn */

    /* Body. */
    e_fx     half_w;         /* half the side of the square footprint, > 0 */
    e_fx     height;         /* > 0 */
    e_fx     head;           /* eye height above the feet: what the follow
                                camera looks at */
    e_fx     dead_head;      /* the same once dead (the body lies flat) */
    e_fx     corpse_length;  /* length of the lying body from the feet to the
                                head, >= 0: e_actor_kill turns it out of
                                walls */

    /* Movement (e_actor_step). */
    e_fx     walk_speed;     /* m/s at move = 1 */
    e_fx     run_factor;     /* speed multiplier with E_INTENT_RUN */
    e_fx     accel;          /* m/s^2 towards the wanted speed, on the ground */
    e_fx     jump_speed;     /* m/s upwards */
    int32_t  turn_rate;      /* angle units per second at turn = 1 */

    /*
     * Animations of a limbed character prefab, by name (e_character_anim): the
     * actor plays anim_run from anim_run_speed, anim_walk from
     * anim_walk_speed, else anim_idle (by the absolute value of its speed). A
     * NULL name, or one the prefab lacks, is the rest pose; any other prefab is
     * drawn whole.
     */
    const char *anim_idle;
    const char *anim_walk;
    const char *anim_run;
    e_fx     anim_walk_speed;   /* m/s */
    e_fx     anim_run_speed;    /* m/s */
    e_fx     anim_wrap;         /* anim_time wraps here, > 0: a multiple of
                                   every looping animation's duration */

    uint8_t  max_health;     /* health of a fresh or revived actor, > 0 */
} e_actor_type;

/* ------------------------------------------------------------------------- */
/* Actor                                                                     */
/* ------------------------------------------------------------------------- */

/* Controllers (e_actor.ctrl and .default_ctrl). */
enum {
    E_CTRL_NONE = 0,    /* nobody: the intent stays as it is (zero after spawn),
                           the actor stands still */
    E_CTRL_PLAYER = 1,  /* the player (only the actor of e_actor_set_player) */
    E_CTRL_AI = 2,      /* the engine's AI (e_ai.h) */
    E_CTRL_SCRIPT = 3,  /* the game's story or test code writes the intent */
    E_CTRL_GAME = 4     /* this and above: the game's own controllers; the
                           engine leaves them alone, like E_CTRL_SCRIPT */
};

/* e_actor.flags. */
#define E_ACTOR_ACTIVE      0x01u  /* the slot is in use */
#define E_ACTOR_PERSISTENT  0x02u  /* never despawned by the AI's spawner
                                      (story characters, the protagonist) */
#define E_ACTOR_IN_VEHICLE  0x04u  /* sits in vehicle `vehicle`: not stepped on
                                      foot, not drawn, its body follows it */
#define E_ACTOR_DEAD        0x08u  /* lies on the floor, ignores its intent,
                                      cannot be hurt or enter a vehicle */
#define E_ACTOR_HIDDEN      0x10u  /* not drawn (set by the game) */
#define E_ACTOR_GAME_FLAGS  0xE0u  /* free for the game: the engine keeps them
                                      until the slot is freed */

/*
 * The state of an AI controller, opaque to everyone but the module that thinks
 * for the actor: e_ai.h gives the fields their meaning for E_CTRL_AI actors. A
 * game with its own controller may use it for the actors the engine's AI does
 * not control. e_actor_spawn and e_actor_revive zero it ("just spawned").
 */
typedef struct e_actor_brain {
    e_fx     target_x;      /* a world position the brain aims at (metres) */
    e_fx     target_z;
    uint16_t timer;         /* a countdown or deadline, units chosen by it */
    uint8_t  mode;          /* its state, 0 = just spawned */
    uint8_t  arg;           /* a free byte for the current mode */
} e_actor_brain;

/* One actor: 76 bytes on the 32-bit targets. */
typedef struct e_actor {
    e_body   body;          /* feet at (x, y, z); half_w and height are the
                               type's (set by e_actor_place) */
    e_angle  heading;       /* facing */
    uint16_t prefab;        /* what is drawn: the type's prefab, which the game
                               may replace for one actor */
    e_fx     speed;         /* signed m/s along the heading, on foot */
    e_intent intent;        /* written by the controller */
    e_actor_brain brain;    /* the controller's private state */
    uint8_t  flags;         /* E_ACTOR_* */
    uint8_t  ctrl;          /* current controller, E_CTRL_* */
    uint8_t  default_ctrl;  /* the controller it goes back to when it stops
                               being the player; never E_CTRL_PLAYER */
    int8_t   vehicle;       /* vehicle index while E_ACTOR_IN_VEHICLE, else -1 */
    uint8_t  type;          /* index into e_actors_config.types */
    uint8_t  health;        /* 0 .. the type's max_health; 0 once dead */
    int8_t   last_attacker; /* actor that hurt it last, or -1 */
    uint8_t  pad;
    uint16_t dead_time;     /* E_ACTOR_DEAD: time since death in 1/64 s ticks
                               (saturates), counted by e_actors_tick */
    uint16_t pad2;
    e_fx     anim_time;     /* seconds of animation, wraps at the type's
                               anim_wrap */
} e_actor;

/* ------------------------------------------------------------------------- */
/* Module                                                                    */
/* ------------------------------------------------------------------------- */

/*
 * Types that stand for one kind (cars, pedestrians), to draw from: a const struct
 * of the game's, for the actors and for the vehicles (e_vehicles_config). The
 * spawner entities name a pool; the AI's lists of types may be its picks.
 */
typedef struct e_type_pool {
    const uint8_t *picks;       /* types, each as many times as it weighs; read
                                   in place */
    uint8_t  npicks;            /* 0: nothing can be drawn */
    uint8_t  first;             /* its types are first .. first + count - 1 */
    uint8_t  count;
} e_type_pool;

/* What e_actors_init needs: a const struct of the game's. */
typedef struct e_actors_config {
    const e_actor_type *types;  /* read in place: static storage */
    uint8_t  ntypes;            /* 1 .. E_MAX_ACTOR_TYPES */
    uint8_t  capacity;          /* actors at once, 1 .. E_MAX_ACTORS; each
                                   costs sizeof(e_actor) of persistent heap */
    uint16_t oneshot;           /* the E_INTENT_GAME bits that act once */
    uint8_t  npools;
    const e_type_pool *pools;   /* in the order of the values of the key `type`
                                   of npc_spawner, read in place; NULL: they are
                                   the types themselves */
} e_actors_config;

/*
 * Starts the module: allocates the pool, empty, with no player. Call it once
 * per e_init, from g_init (the persistent arena is closed afterwards); the
 * other gameplay modules need it first. `cfg` and its type table must stay
 * valid as long as the engine runs. Returns 0, changing nothing, on a NULL or
 * invalid configuration (no type, a capacity of 0 or above E_MAX_ACTORS, a type
 * with half_w, height or anim_wrap <= 0 or max_health 0, a pool with a type
 * that does not exist), when the module
 * already runs, after e_init, or when the heap is full. Without the module the
 * functions below find no actor.
 */
int e_actors_init(e_engine *e, const e_actors_config *cfg);

/* Empties the pool: no actor, no player, the death clock at 0. No event is
 * sent: a game resets its own per-actor data with it. */
void e_actors_reset(e_engine *e);

/*
 * Takes a free slot and puts an actor of type `type` on the floor at (x, z)
 * facing `heading` (as e_actor_place), standing still, with the type's prefab
 * and full health, a zero intent and brain, not in a vehicle, and ctrl =
 * default_ctrl = `ctrl` (E_CTRL_PLAYER is stored as E_CTRL_NONE: use
 * e_actor_set_player to give an actor the controls). `flags` adds to
 * E_ACTOR_ACTIVE (e.g. E_ACTOR_PERSISTENT). Sends E_PLAY_ACTOR_SPAWNED.
 * Returns the index, or -1 when the pool is full or `type` is invalid.
 */
int e_actor_spawn(e_engine *e, int type, e_fx x, e_fx z, e_angle heading, uint8_t ctrl,
                  uint8_t flags);

/*
 * Frees slot `index`, after E_PLAY_ACTOR_REMOVING (an actor in a vehicle
 * leaves the driver's seat empty; the vehicle stays). The player cannot be
 * removed: returns 0, as on an invalid or free slot; 1 when removed.
 * Persistent actors can be removed: the flag only stops the AI's spawner.
 */
int e_actor_remove(e_engine *e, int index);

/* The slot `index` (active or not), or NULL when out of range. */
e_actor *e_actor_get(e_engine *e, int index);

/* The index of an actor of the pool. */
int e_actor_index(e_engine *e, const e_actor *a);

/* Number of active actors; slots of the pool (0 without the module). */
int e_actor_count(e_engine *e);
int e_actor_capacity(e_engine *e);

/* The type of an active actor. */
const e_actor_type *e_actor_type_of(e_engine *e, const e_actor *a);

/* 1 when a spawner may despawn it: active, not persistent, not the player. */
static E_INLINE int e_actor_can_despawn(const e_actor *a)
{
    return (a->flags & (E_ACTOR_ACTIVE | E_ACTOR_PERSISTENT)) == E_ACTOR_ACTIVE &&
           a->ctrl != E_CTRL_PLAYER;
}

/* Alive: not NULL, active and not dead. */
static E_INLINE int e_actor_alive(const e_actor *a)
{
    return a != NULL && (a->flags & (E_ACTOR_ACTIVE | E_ACTOR_DEAD)) == E_ACTOR_ACTIVE;
}

/* ------------------------------------------------------------------------- */
/* The player                                                                */
/* ------------------------------------------------------------------------- */

/*
 * Gives the controls to actor `index`: the previous player, if another actor,
 * goes back to its default_ctrl with a zero intent; the new one gets
 * E_CTRL_PLAYER. Sends E_PLAY_PLAYER_CHANGED (also when the player stays the
 * same). Works on foot or in a vehicle. Returns 1, or 0 (nothing changes) on an
 * invalid or free slot or a dead actor (a corpse cannot be played). A dead
 * player may hand the controls to a living actor.
 */
int e_actor_set_player(e_engine *e, int index);

/* The index of the player, or -1 before e_actor_set_player (and after
 * e_actors_reset). */
int e_actors_player(e_engine *e);

/* The player, or NULL. */
e_actor *e_actor_player(e_engine *e);

/* ------------------------------------------------------------------------- */
/* Movement                                                                  */
/* ------------------------------------------------------------------------- */

/*
 * Puts an actor on the floor at (x, z), facing `heading`, standing still. A
 * position whose footprint straddles a wall is moved into the cell of its
 * centre, against the wall, instead of standing on top of the wall.
 */
void e_actor_place(e_engine *e, e_actor *a, e_fx x, e_fx z, e_angle heading);

/*
 * Applies `in` to an actor on foot for dt seconds, the same way for every
 * controller: tank turning at turn_rate * turn (in the air too), speed towards
 * walk_speed * move (x run_factor with RUN) at accel on the ground only, a jump
 * at jump_speed with JUMP on the ground, then gravity, stairs and walls through
 * e_world_move_box; anim_time advances by dt. USE and the game's bits are
 * ignored here. Does not change a->intent. Not for an actor in a vehicle.
 */
void e_actor_step(e_engine *e, e_actor *a, const e_intent *in, e_fx dt);

/* ------------------------------------------------------------------------- */
/* Health and death                                                          */
/* ------------------------------------------------------------------------- */

/* dead_time ticks per second. */
#define E_ACTOR_DEAD_TICK_HZ 64
/* A duration in seconds (e_fx, >= 0) in dead_time ticks. */
#define E_ACTOR_DEAD_TICKS(sec_fx) ((uint32_t)(sec_fx) >> (E_FX_SHIFT - 6))

/*
 * Takes `amount` health from actor `victim`, hurt by actor `attacker` (-1: a
 * vehicle without driver, a fall, the world; any other index outside the pool
 * is stored as -1). A hit of at least the health left kills it (e_actor_kill).
 * Ignored (returns 0): dead or free slots, amount <= 0, and actors in a vehicle
 * (nothing hurts an actor through its vehicle; e_actor_kill can kill a driver).
 * Records last_attacker; a hit it survives sends E_PLAY_ACTOR_HURT. Returns 1
 * when this call killed it.
 */
int e_actor_damage(e_engine *e, int victim, int amount, int attacker);

/*
 * Kills a living actor at once (dead or free slots are ignored): a driver is
 * first thrown out beside its vehicle (e_vehicle_exit: a vehicle never carries
 * a corpse), then E_ACTOR_DEAD, health 0, zero intent and speed, dead_time 0,
 * last_attacker. The body falls where it stands and lies along its heading,
 * head first, turned back, left or right when the floor corpse_length ahead is
 * a wall. Sends E_PLAY_ACTOR_DIED (the AI's pedestrians around it flee).
 * What becomes of the corpse is up to the AI's spawner (its own ones) or the
 * game.
 */
void e_actor_kill(e_engine *e, int victim, int attacker);

/* Causes of death: the value of E_PLAY_ACTOR_DIED. */
enum {
    E_DEATH_KILLED = 0,     /* e_actor_kill, e_actor_damage, a vehicle */
    E_DEATH_DROWNED = 1     /* e_actor_drown */
};

/*
 * Kills a living actor as e_actor_kill does, with no attacker and the cause
 * E_DEATH_DROWNED. e_play_update calls it for an actor on foot standing in
 * water (e_world_in_water), and for the driver of a vehicle that sinks.
 */
void e_actor_drown(e_engine *e, int victim);

/*
 * Brings a dead actor back to life where it is: clears E_ACTOR_DEAD, full
 * health, dead_time 0, last_attacker -1, a zero intent and brain; the prefab,
 * flags and controllers stay. Sends E_PLAY_ACTOR_REVIVED. Does nothing on a
 * living or free slot.
 */
void e_actor_revive(e_engine *e, int index);

/*
 * Once per frame, after the actors moved (e_play_update does it): adds dt to the
 * dead_time of every corpse, in ticks, saturating at 65535 (~17 min). The
 * fraction of a tick is carried over, so the count is exact on average at any
 * frame rate.
 */
void e_actors_tick(e_engine *e, e_fx dt);

/* ------------------------------------------------------------------------- */
/* Drawing                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * Queues the actors for the next e_render (one dynamic object each, called by
 * e_play_draw): the living ones with their prefab in the animation of their
 * speed, the dead ones lying with the type's corpse prefab. Skips the actors in
 * a vehicle, the hidden ones, and the player while a cutscene with a `player`
 * actor runs (that actor stands in for it).
 */
void e_actors_draw(e_engine *e);

#endif /* E_ACTOR_H */
