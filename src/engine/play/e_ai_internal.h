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

/* Side of the window of a path search, in cells (64 m); the steps a walker keeps
 * of its way; the cells waiting to be searched; the cells searched per frame. */
#define E_AI_PATH_SIDE  32
#define E_AI_PATH_STEPS 24
#define E_AI_PATH_QUEUE 128
#define E_AI_PATH_CELLS 32
/* Moving vehicles the walkers watch at once. */
#define E_AI_MAX_THREATS 8

/* e_ai_walker.path. */
enum {
    E_AI_PATH_NONE = 0,         /* no way asked for */
    E_AI_PATH_WAIT = 1,         /* being searched */
    E_AI_PATH_READY = 2,        /* followed */
    E_AI_PATH_NONE_THERE = 3    /* the search found that it cannot move */
};

/* What the AI keeps of an actor beside its brain: its order and its way.
 * 32 bytes. */
typedef struct e_ai_walker {
    e_fx     x, z;          /* the point of the order */
    int16_t  cx, cz;        /* on foot: the cell of the way it reached. At the
                               wheel: cx is the lane of the order's point */
    uint16_t last_x, last_z;/* where it was when it last moved, 1/16 m */
    uint8_t  steps[E_AI_PATH_STEPS / 4];    /* directions, two bits each */
    uint8_t  nsteps, step;  /* steps of the way, and those done */
    uint8_t  path;          /* E_AI_PATH_* */
    uint8_t  stuck;         /* decisions without moving */
    uint8_t  order;         /* E_AI_ORDER_WANDER... */
    uint8_t  flags;         /* E_AI_ORDER_RUN... */
    uint8_t  state;         /* E_AI_ORDER_BUSY... */
    int8_t   target;        /* the actor of the order, or -1 */
    uint8_t  tries;         /* searches without result */
    uint8_t  pad;
} e_ai_walker;

/* The path search in progress. */
typedef struct e_ai_path {
    int16_t  x0, z0;        /* the cell of the corner of the window */
    uint16_t head, tail;    /* of the queue, wrapping */
    uint16_t start, best;   /* cells of the window; best: the nearest to the goal */
    uint16_t best_d;        /* its distance */
    uint8_t  gx, gz;        /* the goal, in the window */
    int8_t   owner;         /* actor index, -1: none */
    uint8_t  anywhere;
    uint16_t queue[E_AI_PATH_QUEUE];
    uint8_t  prev[E_AI_PATH_SIDE * E_AI_PATH_SIDE / 4]; /* the step that reached a cell */
    uint8_t  seen[E_AI_PATH_SIDE * E_AI_PATH_SIDE / 8];
} e_ai_path;

/* A moving vehicle, this frame. */
typedef struct e_ai_threat {
    const e_vehicle *v;
    e_vec3  f;              /* where it goes (backwards when it reverses) */
    e_fx    reach;          /* how far ahead of its centre it is dangerous */
    e_fx    half_w;         /* and how wide */
    uint8_t traffic;        /* driven by the AI */
    uint8_t pavement;       /* driven by somebody else on the pavement */
} e_ai_threat;

/* e_ai__threat_of. */
enum { E_AI_SAFE = 0, E_AI_CHASED = 1, E_AI_HIT_SOON = 2 };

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
    /* Brings a vehicle of a type and its driver (-1: of the configured ones); the
     * driver's index, or -1. */
    int  (*bring)(e_engine *e, const e_view *view, int vehicle_type, int actor_type,
                  uint8_t flags);
    /* Removes every vehicle the spawner owns. */
    void (*clear)(e_engine *e);
    /* One decision of the driver of vehicle slot i; 1 when a brain thought. */
    int  (*think)(e_engine *e, int i);
    /* The drivers around a danger get away from it. */
    void (*alert)(e_engine *e, e_fx x, e_fx z, e_fx radius);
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
    e_ai_walker *walkers;   /* per actor slot */
    uint8_t *hidden;        /* per actor slot, like e_traffic.hidden */
    uint32_t seed;          /* what e_ai_reset seeds rng with */
    uint32_t rng;           /* xorshift32 state, never 0 */
    uint32_t time;          /* e_fx seconds since the last reset (wraps) */
    uint32_t frame;         /* e_ai_update calls */
    uint16_t cursor;        /* next round-robin slot */
    uint8_t  enabled;
    uint8_t  pass;          /* round robins done, wraps */
    uint8_t  nthreats;
    e_ai_threat threats[E_AI_MAX_THREATS];
    e_ai_path path;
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

/* 1 when an actor (a vehicle) of this type is there. */
static E_INLINE int e_ai__type_there(const e_play *p, int vehicles, int type)
{
    int i, n = vehicles ? e_play__nvehicles(p) : e_play__nactors(p);
    for (i = 0; i < n; i++) {
        if (vehicles ? (p->vehicles->items[i].flags & E_VEHICLE_ACTIVE) &&
                           p->vehicles->items[i].type == type
                     : (p->actors->items[i].flags & E_ACTOR_ACTIVE) &&
                           p->actors->items[i].type == type) {
            return 1;
        }
    }
    return 0;
}

/* One of the n >= 1 entries of a list of actor (vehicle) types. One that is
 * already there is drawn again, once. Draws a random number only when there is a
 * choice. */
static E_INLINE int e_ai__pick(e_engine *e, int vehicles, const uint8_t *list, int n)
{
    struct e_ai *ai = e_ai__module(e);
    int type = list[0];
    if (n > 1) {
        type = list[e_ai__rand_below(ai, (uint32_t)n)];
        if (e_ai__type_there(e_engine_play(e), vehicles, type)) {
            type = list[e_ai__rand_below(ai, (uint32_t)n)];
        }
    }
    return type;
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

/* ------------------------------------------------------------------------- */
/* Walkers (e_ai_walk.c)                                                     */
/* ------------------------------------------------------------------------- */

/* Walkable cell (cx, cz): a bit of the cell. */
static E_INLINE int e_ai__walkable(const e_world *w, int cx, int cz)
{
    return (e_world_cell_at(w, cx, cz)->flags & E_CELL_WALK) != 0;
}

/* Flee mode until at least `seconds` from now (a later deadline already set is
 * kept). */
void e_ai__flee_until(const struct e_ai *ai, e_actor_brain *br, e_fx seconds);

/* The reflex of every frame: a walker that is threatened, or about to step off
 * the pavement (or into a wall when it is off it), thinks at once. */
void e_ai__reflex(e_engine *e, e_actor *a, const e_ai_walker *me);

/* Threats (e_ai_threat.c): lists the moving vehicles, once per frame. */
void e_ai__threats_update(e_engine *e);

/* What threatens a walker: E_AI_SAFE, or the vehicle in *from. */
int e_ai__threat_of(e_engine *e, const e_actor *a, const e_ai_threat **from);

/* Paths (e_ai_path.c). Asks for a way from the actor to cell (gx, gz); 0 when the
 * search is busy with another one. The result comes in the walker's `path`. */
int e_ai__path_request(e_engine *e, int actor, int gx, int gz, int anywhere);

/* Goes on with the search, E_AI_PATH_CELLS cells per frame. */
void e_ai__path_update(e_engine *e);

/* 1 when a walker may go from cell (px, pz) to its neighbour (cx, cz). */
int e_ai__passable(const e_world *w, int cx, int cz, int px, int pz, int anywhere);

/* ------------------------------------------------------------------------- */
/* Spawner (e_ai.c)                                                          */
/* ------------------------------------------------------------------------- */

/* 1 when a thing at (x, z) is hidden: out of the view and not near. */
int e_ai__hidden(const struct e_ai *ai, const e_view *view, e_fx x, e_fx y, e_fx z,
                 e_fx radius);

/* Counts one more hidden run in *runs (or resets it); 1 when `limit` is
 * reached. */
int e_ai__hidden_too_long(uint8_t *runs, int hidden, int limit);

/* 1 when (x, z) is farther than despawn_dist from the camera (the far view adds
 * what it adds to the draw distance, like to spawn_max_dist). */
int e_ai__too_far(const struct e_ai *ai, const e_world *w, const e_view *view, e_fx x, e_fx z);

/* 1 when (x, z) is a valid spawn place: in the ring around the camera, in the
 * active chunks, out of view. */
int e_ai__spawn_place(const struct e_ai *ai, const e_world *w, const e_view *view, e_fx x,
                      e_fx z, e_fx radius);

/* 1 when no actor on foot is within r_actor of (x, z) and no vehicle within
 * r_vehicle. */
int e_ai__place_free(e_engine *e, e_fx x, e_fx z, e_fx r_actor, e_fx r_vehicle);

#endif /* E_AI_INTERNAL_H */
