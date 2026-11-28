/*
 * g_character.h - the generic character (task T11): the player, the
 * pedestrians and the story characters are all a g_character, moved by one
 * function from a g_intent, whatever produced the intent.
 *
 * Units (the whole game):
 *   - positions and distances: e_fx 16.16 metres, world axes of e_world.h
 *     (X east, Y up, Z south);
 *   - angles: e_angle, 65536 = one turn, 0 = north (-Z), counter-clockwise
 *     seen from above (a quarter turn faces west, -X);
 *   - speeds: e_fx metres per second; dt: e_fx seconds.
 *
 * ---------------------------------------------------------------------------
 * Ownership
 * ---------------------------------------------------------------------------
 * The pool of G_MAX_CHARACTERS characters is a static array in g_character.c
 * (no heap). Slots are addressed by index (0 .. G_MAX_CHARACTERS - 1), which
 * stays valid until g_character_remove: other modules store indices, never
 * pointers across frames. Who writes what:
 *   - g_character.c: the pool, spawn and remove, g_character_step (body,
 *     heading, speed), the drawing of characters on foot;
 *   - game.c: which character is the player (g_state.player, g_set_player)
 *     and the player controller's intent (g_intent_from_input);
 *   - g_ai.c: `intent` of the characters it controls (G_CTRL_PEDESTRIAN,
 *     including AI drivers) and the whole `brain`; spawning and despawning
 *     pedestrians;
 *   - g_vehicle.c: G_CHAR_IN_VEHICLE and `vehicle` (entering and leaving), and
 *     the body of a character sitting in a car (kept at the car's position).
 *   - G_CTRL_SCRIPT characters: story or test code writes `intent` directly;
 *     nothing else touches it.
 *
 * ---------------------------------------------------------------------------
 * Intents
 * ---------------------------------------------------------------------------
 * A controller fills `ch->intent` (the player controller every frame, an AI
 * brain a few times per second); game.c applies it every frame with
 * g_character_step (on foot) or g_vehicle_step (driving). `move`, `turn` and
 * G_INTENT_RUN are levels that hold until the controller changes them;
 * G_INTENT_JUMP and G_INTENT_USE are one-shot: game.c clears them once the
 * frame has applied them, so a brain that sets them once acts once.
 */
#ifndef G_CHARACTER_H
#define G_CHARACTER_H

#include "e_engine.h"

/* ------------------------------------------------------------------------- */
/* Size and movement (every character; the values of the T8 player)          */
/* ------------------------------------------------------------------------- */

/* Box: 0.5 m square footprint, 1.8 m tall (the player prefab's size). */
#define G_CHAR_HALF_W     E_FX_FRAC(1, 4)
#define G_CHAR_HEIGHT     E_FX_FRAC(9, 5)
/* Eye height above the feet: the follow camera's focus. */
#define G_CHAR_HEAD       E_FX_FRAC(8, 5)

#define G_WALK_SPEED      E_FX(4)              /* m/s at move = 1 */

/* Limbed characters (e_draw_character): the most parts of the game's
 * character objects (player and pedestrian: 6), the speeds above which they
 * walk and run (else "idle"), and the wrap of anim_time (a multiple of every
 * looping animation's duration: 0.5, 0.8 and 2 s). */
#define G_CHAR_PARTS       6
#define G_CHAR_ANIM_WALK   E_FX_FRAC(1, 5)      /* 0.2 m/s */
#define G_CHAR_ANIM_RUN    E_FX_FRAC(22, 5)     /* 4.4 m/s: above a walk */
#define G_CHAR_ANIM_WRAP   E_FX(64)
#define G_RUN_FACTOR      E_FX_FRAC(9, 5)      /* x1.8 with G_INTENT_RUN */
#define G_ACCEL           E_FX(24)             /* m/s^2 towards the wanted speed */
#define G_TURN_RATE       0x8000               /* angle units/s at turn = 1: 180 deg/s */
#define G_JUMP_SPEED      E_FX_FRAC(9, 2)      /* 4.5 m/s, a ~1 m high jump */

/* ------------------------------------------------------------------------- */
/* Intent                                                                    */
/* ------------------------------------------------------------------------- */

/* g_intent.buttons */
#define G_INTENT_RUN      0x01u   /* level: run (x G_RUN_FACTOR) while set */
#define G_INTENT_JUMP     0x02u   /* one-shot: jump if on the ground */
#define G_INTENT_USE      0x04u   /* one-shot: enter the nearby car / leave the car */
#define G_INTENT_FIRE     0x08u   /* level: shoot the current weapon while set
                                     (on foot; g_weapon_update, M6) */
#define G_INTENT_NEXT_WEAPON 0x10u /* one-shot: switch to the next weapon held */
#define G_INTENT_ONESHOT  (G_INTENT_JUMP | G_INTENT_USE | G_INTENT_NEXT_WEAPON)

/*
 * What a controller wants a character (or the car it drives) to do this
 * frame. The same struct drives a character on foot and a vehicle:
 *                 on foot (g_character_step)      driving (g_vehicle_step)
 *   move  -1..1   walk forward (+) / backward (-)  throttle (+) / brake, reverse (-)
 *   turn  -1..1   turn left (+, CCW) / right (-)   steer left (+) / right (-)
 *   RUN           run                              (unused)
 *   JUMP          jump                             (unused)
 *   USE           enter the car within reach       leave the car
 * move and turn are e_fx in [-E_FX_ONE, E_FX_ONE]; values outside are
 * clamped. The player controller only produces -1, 0 and +1; AI brains may
 * use anything in between (half speed, gentle turn).
 */
typedef struct g_intent {
    e_fx    move;
    e_fx    turn;
    uint8_t buttons;    /* G_INTENT_* bits */
    uint8_t pad[3];
} g_intent;

/* ------------------------------------------------------------------------- */
/* Character                                                                 */
/* ------------------------------------------------------------------------- */

#define G_MAX_CHARACTERS  12

/* Controller kinds (g_character.ctrl and .default_ctrl). */
enum {
    G_CTRL_NONE = 0,        /* nobody: the intent stays as it is (zero after
                               spawn), the character stands still */
    G_CTRL_PLAYER = 1,      /* the player's input (only g_state.player) */
    G_CTRL_PEDESTRIAN = 2,  /* g_ai: walks the sidewalks, drives a car it is
                               in */
    G_CTRL_SCRIPT = 3       /* story or test code writes the intent */
};

/* g_character.flags. Bits 0x10..0x80 are free for T13 / T14 (additive). */
#define G_CHAR_ACTIVE      0x01u  /* the slot is in use */
#define G_CHAR_PERSISTENT  0x02u  /* never despawned by the spawner (story
                                     characters, the protagonist) */
#define G_CHAR_DEAD        0x08u  /* dead (M6): lies on the floor, ignores its
                                     intent, cannot be hit or enter a car; the
                                     spawner removes it, or respawns the player */
#define G_CHAR_IN_VEHICLE  0x04u  /* sits in vehicles[vehicle]: not stepped on
                                     foot, not drawn, its body follows the car */

/* Health of a fresh character. */
#define G_CHAR_MAX_HEALTH  100

/* Bytes of g_character.brain. */
#define G_BRAIN_SIZE       12

/*
 * The brain state of an AI controller: opaque to everyone but g_ai.c, which
 * gives the fields their meaning (documented in g_ai.h). g_character_spawn
 * zeroes it, and g_ai treats an all-zero brain as "just spawned, decide
 * now". Suggested use for a pedestrian: target = the corner it walks to,
 * timer = time left before the next decision, mode = walk / wait / flee.
 */
typedef struct g_brain {
    e_fx     target_x;      /* a world position the brain aims at (metres) */
    e_fx     target_z;
    uint16_t timer;         /* a countdown, units chosen by g_ai */
    uint8_t  mode;          /* g_ai's state, 0 = just spawned */
    uint8_t  arg;           /* a free byte for the current mode */
} g_brain;

typedef struct g_character {
    e_body   body;          /* feet at (x, y, z); half_w = G_CHAR_HALF_W,
                               height = G_CHAR_HEIGHT; e_world_move_box */
    e_angle  heading;       /* facing, 0 = north, CCW */
    uint16_t prefab;        /* index into e_game_data.prefabs, drawn at the
                               feet turned by heading */
    e_fx     speed;         /* signed m/s along the heading (on foot) */
    g_intent intent;        /* written by the controller, applied by game.c */
    g_brain  brain;         /* g_ai's private state */
    uint8_t  flags;         /* G_CHAR_* */
    uint8_t  ctrl;          /* current controller, G_CTRL_* */
    uint8_t  default_ctrl;  /* the controller it goes back to when it stops
                               being the player (g_set_player); never
                               G_CTRL_PLAYER */
    int8_t   vehicle;       /* vehicle index while G_CHAR_IN_VEHICLE, else -1 */

    /* Combat (M6). */
    uint8_t  health;        /* 0..G_CHAR_MAX_HEALTH; 0 once G_CHAR_DEAD */
    uint8_t  weapon;        /* the weapon in hand, G_WPN_* (g_weapon.h) */
    uint8_t  fire_cd;       /* g_weapon's cooldown before the next shot, in
                               G_WPN_TICK units (owned by g_weapon.c) */
    int8_t   last_attacker; /* character index that hurt it last, or -1 */
    uint16_t ammo[2];       /* rounds of G_WPN_PISTOL and G_WPN_RIFLE
                               (index G_WPN_x - 1); 0 = not held */
    uint16_t dead_time;     /* G_CHAR_DEAD: time since death in 1/64 s
                               (saturates), for despawn and player respawn */
    e_fx     anim_time;     /* seconds of animation (limbed characters),
                               wraps after G_CHAR_ANIM_WRAP */
} g_character;

/* ------------------------------------------------------------------------- */
/* Pool                                                                      */
/* ------------------------------------------------------------------------- */

/* Empties the pool (g_init). */
void g_characters_reset(void);

/*
 * Takes a free slot and puts a character on the floor at (x, z) facing
 * `heading` (as g_character_place), standing still, with prefab
 * DATA_PREFAB_PLAYER, a zero intent and brain, not in a vehicle, and
 * ctrl = default_ctrl = `ctrl` (G_CTRL_PLAYER is stored as G_CTRL_NONE: use
 * g_set_player to give a character the controls). `flags` adds to
 * G_CHAR_ACTIVE (e.g. G_CHAR_PERSISTENT). Returns the index, or -1 when the
 * pool is full.
 */
int g_character_spawn(e_engine *e, e_fx x, e_fx z, e_angle heading, uint8_t ctrl,
                      uint8_t flags);

/*
 * Frees slot `index`. A character in a car is taken out of it first (the
 * car's driver becomes -1, the car stays). The player cannot be removed:
 * returns 0 (and on an invalid or free slot); 1 when removed. Persistent
 * characters can be removed: G_CHAR_PERSISTENT only stops the spawner.
 */
int g_character_remove(int index);

/* The slot `index` (active or not), or NULL when out of range. */
g_character *g_character_get(int index);

/* The index of a character of the pool. */
int g_character_index(const g_character *ch);

/* Number of active characters. */
int g_character_count(void);

/* 1 when the spawner may despawn it: active, not persistent, not the player
 * (ctrl != G_CTRL_PLAYER). A character in a car goes with its car. */
int g_character_can_despawn(const g_character *ch);

/* ------------------------------------------------------------------------- */
/* Movement and drawing                                                      */
/* ------------------------------------------------------------------------- */

/*
 * Puts a character on the floor at (x, z), facing `heading`, standing still.
 * A position whose footprint straddles a wall is moved into the cell of its
 * centre, against the wall, instead of standing on top of the wall.
 */
void g_character_place(e_engine *e, g_character *ch, e_fx x, e_fx z, e_angle heading);

/*
 * Applies `in` to a character on foot for dt seconds, the same way for every
 * controller: tank turning at G_TURN_RATE * turn (in the air too), speed
 * towards G_WALK_SPEED * move (x G_RUN_FACTOR with RUN) at G_ACCEL on the
 * ground only, a jump at G_JUMP_SPEED with JUMP on the ground, then gravity,
 * stairs and walls through e_world_move_box. USE is ignored here (game.c
 * handles it). Does not change ch->intent. Must not be called while
 * G_CHAR_IN_VEHICLE.
 */
void g_character_step(e_engine *e, g_character *ch, const g_intent *in, e_fx dt);

/*
 * The player controller: UP / DOWN move +1 / -1, LEFT / RIGHT turn +1 / -1,
 * A held = RUN, B pressed = JUMP, Y pressed = USE (see the controls in
 * game.h).
 */
g_intent g_intent_from_input(const e_input *in);

/* ------------------------------------------------------------------------- */
/* Health and death (M6, task T16)                                           */
/* ------------------------------------------------------------------------- */

/* Alive: active and not G_CHAR_DEAD. */
static E_INLINE int g_character_alive(const g_character *ch)
{
    return ch != NULL && (ch->flags & (G_CHAR_ACTIVE | G_CHAR_DEAD)) == G_CHAR_ACTIVE;
}

/* dead_time ticks per second (g_character.dead_time counts 1/64 s). */
#define G_CHAR_DEAD_TICK_HZ 64
/* A duration in seconds (e_fx, >= 0) in dead_time ticks. */
#define G_CHAR_DEAD_TICKS(sec_fx) ((uint32_t)(sec_fx) >> (E_FX_SHIFT - 6))

/* Length of the corpse prefab (DATA_PREFAB_CORPSE, T15: the red box lying
 * flat, 0.5 x 0.35 x 1.8 m, pivot at the feet end) along its heading, from
 * the feet to the head. g_character_kill keeps it out of walls. */
#define G_CHAR_CORPSE_LENGTH E_FX_FRAC(9, 5)

/*
 * Takes `amount` health from character `victim`, hurt by character
 * `attacker` (-1: a car without driver, a fall, the world; any other value
 * outside the pool is stored as -1). Health never goes below 0: a hit of at
 * least the health left kills it (g_character_kill). Ignored (returns 0):
 * dead or inactive victims, amount <= 0, and characters in a car (nothing
 * hurts a character through its car; use g_character_kill to kill a
 * driver). Records last_attacker. Returns 1 when this call killed it.
 * Called by g_weapon.c (shots, T17) and g_vehicle.c (crushing, T16).
 */
int g_character_damage(e_engine *e, int victim, int amount, int attacker);

/*
 * Kills a living character at once (dead or inactive ones are ignored):
 * G_CHAR_DEAD, health 0, zero intent and speed, dead_time 0, last_attacker.
 *   - A driver is thrown out dead beside its car first (g_vehicle_exit): the
 *     car loses its driver, stops being AI-driven and coasts to a stop with
 *     a zero intent. (The seat cannot hold a corpse: v->driver == i exactly
 *     when i is G_CHAR_IN_VEHICLE, g_vehicle.h.)
 *   - The body falls where it stands (game.c steps it with a zero intent)
 *     and lies flat along its heading, head first (g_characters_draw). The
 *     heading is turned (back, left, right) when the cells G_CHAR_CORPSE_LENGTH
 *     ahead are a wall, so the body does not lie inside a building.
 *   - Pedestrians within G_AI_DEATH_ALARM_RADIUS flee (g_ai_alert).
 * A dead AI pedestrian is removed by the spawner (g_ai.h); a dead player is
 * revived at the spawn point by game.c after G_PLAYER_RESPAWN_TIME.
 * Weapons and ammo are kept.
 */
void g_character_kill(e_engine *e, int victim, int attacker);

/*
 * Brings a dead character back to life where it is: clears G_CHAR_DEAD,
 * full health (G_CHAR_MAX_HEALTH), dead_time 0, last_attacker -1, fire_cd 0,
 * a zero intent and brain. It keeps its weapon in hand, its ammo, its prefab,
 * its flags and controllers. Does nothing on a living or free slot. game.c
 * calls it to respawn the player (then moves it with g_place).
 */
void g_character_revive(int index);

/*
 * Once per frame (game.c, after the characters moved): adds dt to the
 * dead_time of every corpse, in 1/64 s ticks, saturating at 65535 (~17 min).
 * A file-local clock keeps the fraction of a tick, so the count is exact on
 * average at any frame rate.
 */
void g_characters_tick(e_fx dt);

/* Queues every active character that is not in a vehicle for e_render
 * (e_draw_prefab, one dynamic object each): the living ones standing with
 * their prefab, the dead ones lying with the corpse prefab
 * (DATA_PREFAB_CORPSE, T15) at their feet, turned by their heading (the
 * head G_CHAR_CORPSE_LENGTH ahead). */
void g_characters_draw(e_engine *e);

#endif /* G_CHARACTER_H */
