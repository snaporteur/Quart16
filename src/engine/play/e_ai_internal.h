/*
 * e_ai_internal.h - the state of the AI and what its parts share: the module
 * (e_ai.c: scheduling, spawner, alerts), the walker brain (e_ai_walk.c) and the
 * traffic (e_ai_traffic.c). Private to those and to the tests.
 */
#ifndef E_AI_INTERNAL_H
#define E_AI_INTERNAL_H

#include "e_play_internal.h"

/* Ticks of the AI's clock, the unit of the walkers' deadlines: 1/32 s (2^11
 * e_fx units). */
#define E_AI_TICK_SHIFT 11
#define E_AI_TICKS(sec_fx) ((uint16_t)((uint32_t)(sec_fx) >> E_AI_TICK_SHIFT))

/* What the spawner counts before it spawns. */
typedef struct e_ai_census {
    int free_actors;    /* inactive actor slots */
    int free_vehicles;  /* inactive vehicle slots (traffic) */
    int non_ai;         /* active actors the spawner does not own, nor its
                           drivers */
    int walkers;        /* walkers it owns */
    int vehicles;       /* vehicles it owns (traffic) */
} e_ai_census;

/* What the traffic offers the AI, set by e_ai_traffic_init: through pointers, so
 * that a game without traffic does not link it. */
typedef struct e_traffic_ops {
    void (*reset)(e_engine *e);
    /* Removes the vehicles far or hidden for too long. */
    void (*despawn)(e_engine *e, const e_view *view);
    /* Fills free_vehicles and vehicles. */
    void (*count)(e_engine *e, e_ai_census *c);
    /* Spawns a vehicle if the census allows it; returns 1 when it tried (the
     * census is then stale). */
    int  (*spawn)(e_engine *e, const e_view *view, const e_ai_census *c);
    /* Removes every vehicle the spawner owns. */
    void (*clear)(e_engine *e);
    /* One decision of the driver of vehicle slot i; 1 when a brain thought. */
    int  (*think)(e_engine *e, int i);
} e_traffic_ops;

/* The traffic (persistent arena). */
typedef struct e_traffic {
    const e_traffic_ops *ops;
    const e_traffic_config *cfg;
    uint8_t *hidden;    /* per vehicle slot: spawner runs out of view,
                           saturated */
    uint8_t  spawned;   /* a vehicle spawned once: room is kept for all the
                           drivers */
} e_traffic;

/* The module (persistent arena). */
struct e_ai {
    const e_ai_config *cfg;
    e_traffic *traffic;     /* NULL without e_ai_traffic_init */
    uint8_t *hidden;        /* per actor slot, like e_traffic.hidden */
    uint32_t seed;          /* what e_ai_reset seeds rng with */
    uint32_t rng;           /* xorshift32 state, never 0 */
    uint32_t time;          /* e_fx seconds since the last reset (wraps) */
    uint32_t frame;         /* e_ai_update calls */
    uint16_t cursor;        /* next round-robin slot */
    uint8_t  enabled;
};

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static E_INLINE struct e_ai *e_ai__module(e_engine *e)
{
    return e_engine_play(e)->ai;
}

static E_INLINE uint32_t e_ai__rand(struct e_ai *ai)
{
    uint32_t x = ai->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    ai->rng = x;
    return x;
}

/* A random number in [0, n) (no division). */
static E_INLINE uint32_t e_ai__rand_below(struct e_ai *ai, uint32_t n)
{
    return (uint32_t)(((uint64_t)e_ai__rand(ai) * n) >> 32);
}

/* One of the n >= 1 entries of a type list; draws a random number only when
 * there is a choice. */
static E_INLINE int e_ai__pick(struct e_ai *ai, const uint8_t *list, int n)
{
    return list[n > 1 ? (int)e_ai__rand_below(ai, (uint32_t)n) : 0];
}

/* Squared horizontal distance, in m^2 (e_fx). */
static E_INLINE e_fx e_ai__dist2(e_fx ax, e_fx az, e_fx bx, e_fx bz)
{
    int64_t dx = (int64_t)ax - bx, dz = (int64_t)az - bz;
    int64_t d2 = (dx * dx + dz * dz) >> E_FX_SHIFT;
    return d2 > E_FX_MAX ? E_FX_MAX : (e_fx)d2;
}

static E_INLINE int e_ai__within(e_fx ax, e_fx az, e_fx bx, e_fx bz, e_fx r)
{
    return e_ai__dist2(ax, az, bx, bz) < e_fxmul(r, r);
}

/* The yaw that faces from (0, 0) along (dx, dz): forward is (-sin, -cos). */
static E_INLINE e_angle e_ai__yaw_of(e_fx dx, e_fx dz)
{
    return e_atan2(-dx, -dz);
}

/* The cell column or row of a coordinate. */
static E_INLINE int e_ai__cell(e_fx v)
{
    return (int)(v >> E_CELL_SHIFT);
}

/* 1 when `ground` is one of the n listed. */
static E_INLINE int e_ai__listed(const uint8_t *grounds, int n, uint8_t ground)
{
    int i;
    for (i = 0; i < n; i++) {
        if (grounds[i] == ground) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Walkers (e_ai_walk.c)                                                     */
/* ------------------------------------------------------------------------- */

/* Walkable cell (cx, cz), see e_ai_config.walk_grounds. */
int e_ai__walkable(const struct e_ai *ai, const e_world *w, int cx, int cz);

/* Flee mode until at least `seconds` from now (a later deadline already set is
 * kept). */
void e_ai__flee_until(const struct e_ai *ai, e_actor_brain *br, e_fx seconds);

/* The reflex of every frame: a walker about to step off the pavement (or into a
 * wall when it is off it) stops and thinks at once. */
void e_ai__reflex(e_engine *e, e_actor *a);

/* ------------------------------------------------------------------------- */
/* Spawner (e_ai.c)                                                          */
/* ------------------------------------------------------------------------- */

/* 1 when a thing at (x, z) is hidden: out of the view and not near. */
int e_ai__hidden(const struct e_ai *ai, const e_view *view, e_fx x, e_fx y, e_fx z,
                 e_fx radius);

/* Counts one more hidden run in *runs (or resets it); 1 when `limit` is
 * reached. */
int e_ai__hidden_too_long(uint8_t *runs, int hidden, int limit);

/* 1 when (x, z) is farther than despawn_dist from the camera. */
int e_ai__too_far(const struct e_ai *ai, const e_view *view, e_fx x, e_fx z);

/* 1 when (x, z) is a valid spawn place: in the ring around the camera, in the
 * active chunks, out of view. */
int e_ai__spawn_place(const struct e_ai *ai, const e_world *w, const e_view *view, e_fx x,
                      e_fx z, e_fx radius);

/* 1 when no actor on foot is within r_actor of (x, z) and no vehicle within
 * r_vehicle. */
int e_ai__place_free(e_engine *e, e_fx x, e_fx z, e_fx r_actor, e_fx r_vehicle);

#endif /* E_AI_INTERNAL_H */
