/*
 * e_play_internal.h - what the engine and the gameplay modules share, private to
 * the engine (and to the tests that measure its internals): the module hub of an
 * engine, the layout of the actor and vehicle pools, and the pointers through
 * which a module reaches an optional one without linking it.
 */
#ifndef E_PLAY_INTERNAL_H
#define E_PLAY_INTERNAL_H

#include "e_play.h"

/* What the vehicle module offers the others, set by e_vehicles_init. */
typedef struct e_vehicle_ops {
    void (*react)(e_engine *e, const e_play_event *ev);
    void (*reset)(e_engine *e);
    void (*update)(e_engine *e, e_fx dt, int frozen);
    void (*draw)(e_engine *e);
    int  (*try_enter)(e_engine *e, int actor);
    void (*exit)(e_engine *e, int vehicle);
    int  (*spawn)(e_engine *e, int type, e_fx x, e_fx z, e_angle heading, uint8_t flags);
    int  (*remove)(e_engine *e, int vehicle);
} e_vehicle_ops;

/* What the AI module offers the frame, set by e_ai_init. */
typedef struct e_ai_ops {
    void (*react)(e_engine *e, const e_play_event *ev);
    void (*reset)(e_engine *e);
    void (*update)(e_engine *e, e_fx dt);
    int  (*order)(e_engine *e, int actor, int kind, e_fx x, e_fx z, int target, unsigned flags);
    int  (*order_state)(e_engine *e, int actor);
    int  (*order_kind)(e_engine *e, int actor);
    /* One of the n >= 1 entries of a list of actor (vehicle) types. */
    int  (*pick)(e_engine *e, int vehicles, const uint8_t *list, int n);
} e_ai_ops;

/* The actor module (persistent arena). */
typedef struct e_actors {
    const e_actors_config *cfg;
    e_actor *items;             /* cfg->capacity slots */
    uint32_t clock;             /* e_actors_tick: e_fx seconds, wraps; only its
                                   1/64 s ticks (bits 10 and up) are used */
    int16_t  player;            /* actor index, or -1 */
} e_actors;

/* The vehicle module (persistent arena). */
typedef struct e_vehicles {
    const e_vehicle_ops *ops;
    const e_vehicles_config *cfg;
    e_vehicle *items;           /* cfg->capacity slots */
} e_vehicles;

struct e_ai;                    /* e_ai_internal.h */

/* The gameplay modules of one engine: part of the engine state, cleared by
 * e_init. A NULL module is not started. */
typedef struct e_play {
    e_actors   *actors;
    e_vehicles *vehicles;
    struct e_ai *ai;
    const e_ai_ops *ai_ops;     /* non-NULL when `ai` is */
    e_play_listener_fn listener;
    void *user;                 /* of the listener */
    void (*logic_react)(e_engine *e, const e_play_event *ev); /* set by
                                   e_play_classes (e_play_classes.h) */
    e_ent_move *moves;          /* the poses of the doors, NULL without any */
} e_play;

/* The hub of an engine (e_engine.c). */
e_play *e_engine_play(e_engine *e);

/* Sends an event: the vehicles react, then the AI, the logic, then the game's listener.
 * Unused indices are -1. */
void e_play__emit(e_engine *e, int kind, int actor, int other, int vehicle, int32_t value);

/* 1 when the pools of a configuration only name types it has. */
static E_INLINE int e_play__pools_ok(const e_type_pool *pools, int npools, int ntypes)
{
    int i, k;
    if (pools == NULL) return npools == 0;
    for (i = 0; i < npools; i++) {
        if (pools[i].first + pools[i].count > ntypes ||
            (pools[i].npicks > 0 && pools[i].picks == NULL)) {
            return 0;
        }
        for (k = 0; k < pools[i].npicks; k++) {
            if (pools[i].picks[k] >= ntypes) return 0;
        }
    }
    return 1;
}

/* The number of actor and vehicle slots, 0 without the module. */
static E_INLINE int e_play__nactors(const e_play *p)
{
    return p->actors != NULL ? p->actors->cfg->capacity : 0;
}

static E_INLINE int e_play__nvehicles(const e_play *p)
{
    return p->vehicles != NULL ? p->vehicles->cfg->capacity : 0;
}

/* The type of an active actor or vehicle of a started module. */
static E_INLINE const e_actor_type *e_play__actor_type(const e_actors *m, const e_actor *a)
{
    return &m->cfg->types[a->type];
}

static E_INLINE const e_vehicle_type *e_play__vehicle_type(const e_vehicles *m,
                                                           const e_vehicle *v)
{
    return &m->cfg->types[v->type];
}

/* The type to spawn: `key` is a pool of the configuration, or without pools the
 * type itself, and `object` 1 + a place in the pool, or 0 to draw. -1 for none. */
static E_INLINE int e_play__pool_type(e_engine *e, int vehicles, const e_type_pool *pools,
                                      int npools, int key, int object)
{
    const e_play *p = e_engine_play(e);
    if (pools == NULL) return key;
    if (key < 0 || key >= npools) return -1;
    pools += key;
    if (object > 0) return object <= pools->count ? pools->first + object - 1 : -1;
    if (pools->npicks == 0) return -1;
    return p->ai_ops != NULL ? p->ai_ops->pick(e, vehicles, pools->picks, pools->npicks)
                             : pools->picks[0];
}

#endif /* E_PLAY_INTERNAL_H */
