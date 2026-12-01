/*
 * e_ai.c - the AI module (e_ai.h): scheduling, the spawner and the alerts. The
 * walker brain is in e_ai_walk.c, its paths in e_ai_path.c, what frightens it in
 * e_ai_threat.c; the traffic is in e_ai_traffic.c, reached through pointers
 * (e_ai_internal.h).
 *
 * Every frame e_ai_update:
 *   1. advances the clock (for the brains' deadlines);
 *   2. every spawn_period frames runs the spawner: despawns far or long hidden
 *      AI actors and vehicles, then spawns at most one vehicle (with its driver)
 *      and one walker out of view;
 *   3. runs the walkers' reflex and up to urgent_per_frame urgent decisions;
 *   4. runs thinks_per_frame decisions in round robin over the actor slots and
 *      the vehicle slots.
 * A decision only writes intents (and brain state).
 */
#include "e_ai_internal.h"
#include "e_memory.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* Spawner                                                                   */
/* ------------------------------------------------------------------------- */

/* 1 for the corpse of an AI walker, on foot, that the spawner may remove. */
static int e_ai_owns_corpse(const e_actor *a)
{
    return (a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE | E_ACTOR_DEAD)) ==
               (E_ACTOR_ACTIVE | E_ACTOR_DEAD) &&
           a->ctrl == E_CTRL_AI && e_actor_can_despawn(a);
}

/* 1 for a walker the spawner owns. */
static int e_ai_owns_walker(const e_actor *a)
{
    return e_ai_is_walker(a) && e_actor_can_despawn(a);
}

/* 1 when cell (cx, cz) is in the active chunks. */
static int e_ai_cell_active(const e_world *w, int cx, int cz)
{
    int kx = cx >> (E_CHUNK_SHIFT - E_CELL_SHIFT), kz = cz >> (E_CHUNK_SHIFT - E_CELL_SHIFT);
    return cx >= 0 && cz >= 0 && cx < w->cells_w && cz < w->cells_h &&
           kx >= w->active_x0 && kx < w->active_x1 && kz >= w->active_z0 &&
           kz < w->active_z1;
}

int e_ai__hidden(const struct e_ai *ai, const e_view *view, e_fx x, e_fx y, e_fx z,
                 e_fx radius)
{
    if (e_ai__within(x, z, view->pos.x, view->pos.z, ai->cfg->spawn_min_dist)) {
        return 0;
    }
    return !e_view_sphere_visible(view, e_v3(x, y + E_FX(1), z), radius);
}

int e_ai__hidden_too_long(uint8_t *runs, int hidden, int limit)
{
    if (!hidden) {
        *runs = 0;
        return 0;
    }
    if (*runs < 255) {
        (*runs)++;
    }
    return *runs >= limit;
}

/* How much farther than the config's distances the far view reaches. */
static E_INLINE e_fx e_ai_far_extra(const e_world *w)
{
    return e_world_draw_distance(w) - E_DRAW_DISTANCE;
}

int e_ai__too_far(const struct e_ai *ai, const e_world *w, const e_view *view, e_fx x, e_fx z)
{
    e_fx far = ai->cfg->despawn_dist + e_ai_far_extra(w);
    return e_ai__dist2(x, z, view->pos.x, view->pos.z) > e_fxmul(far, far);
}

int e_ai__spawn_place(const struct e_ai *ai, const e_world *w, const e_view *view, e_fx x,
                      e_fx z, e_fx radius)
{
    e_fx near_ = ai->cfg->spawn_min_dist, far_ = ai->cfg->spawn_max_dist + e_ai_far_extra(w);
    e_fx d2 = e_ai__dist2(x, z, view->pos.x, view->pos.z);
    if (d2 < e_fxmul(near_, near_) || d2 > e_fxmul(far_, far_) ||
        !e_ai_cell_active(w, e_ai__cell(x), e_ai__cell(z))) {
        return 0;
    }
    return !e_view_sphere_visible(view, e_v3(x, e_world_height_at(w, x, z) + E_FX(1), z),
                                  radius);
}

int e_ai__place_free(e_engine *e, e_fx x, e_fx z, e_fx r_actor, e_fx r_vehicle)
{
    const e_play *p = e_engine_play(e);
    int i;
    for (i = 0; i < e_play__nactors(p); i++) {
        const e_actor *a = &p->actors->items[i];
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE)) == E_ACTOR_ACTIVE &&
            e_ai__within(x, z, a->body.x, a->body.z, r_actor)) {
            return 0;
        }
    }
    for (i = 0; i < e_play__nvehicles(p); i++) {
        const e_vehicle *v = &p->vehicles->items[i];
        if ((v->flags & E_VEHICLE_ACTIVE) &&
            e_ai__within(x, z, v->body.x, v->body.z, r_vehicle)) {
            return 0;
        }
    }
    return 1;
}

/* The actors' half of the census (the traffic adds the vehicles). */
static void e_ai_count(e_engine *e, e_ai_census *c)
{
    const struct e_ai *ai = e_ai__module(e);
    int i, n = e_actor_capacity(e);
    memset(c, 0, sizeof(*c));
    for (i = 0; i < n; i++) {
        const e_actor *a = e_actor_get(e, i);
        if (!(a->flags & E_ACTOR_ACTIVE)) {
            c->free_actors++;
        } else if (e_ai_owns_walker(a)) {
            c->walkers++;
        } else if (!(a->ctrl == E_CTRL_AI && (a->flags & E_ACTOR_IN_VEHICLE) &&
                     e_actor_can_despawn(a))) {
            c->non_ai++;
        }
    }
    if (ai->traffic != NULL) {
        ai->traffic->ops->count(e, c);
    }
}

/* The view of the engine's camera. */
static void e_ai_view(e_engine *e, e_view *view)
{
    e_view_setup(view, e_engine_camera(e));
    e_view_set_far(view, e_world_draw_distance(e_engine_world(e)));
}

/* A walker of a type (-1: one of the configured ones) at a random place out of view.
 * Returns its index, or -1. */
static int e_ai_bring_walker(e_engine *e, const e_view *view, int type, uint8_t flags)
{
    struct e_ai *ai = e_ai__module(e);
    const e_ai_config *cfg = ai->cfg;
    const e_world *w = e_engine_world(e);
    int t;
    for (t = 0; t < cfg->spawn_tries; t++) {
        e_angle yaw = (e_angle)e_ai__rand(ai);
        e_fx r = cfg->spawn_min_dist +
                 (e_fx)e_ai__rand_below(ai, (uint32_t)(cfg->spawn_max_dist +
                                                       e_ai_far_extra(w) -
                                                       cfg->spawn_min_dist));
        e_vec3 f = e_yaw_forward(yaw);
        int cx = e_ai__cell(view->pos.x + e_fxmul(f.x, r));
        int cz = e_ai__cell(view->pos.z + e_fxmul(f.z, r));
        e_fx x = e_ai_cell_centre(cx), z = e_ai_cell_centre(cz);
        e_angle heading;
        int i;
        /* Nothing that can disappear stands there (the compiler left out the
         * cells the scenery fills). */
        if ((e_world_cell_at(w, cx, cz)->flags & (E_CELL_WALK | E_CELL_CROSSING)) !=
                E_CELL_WALK ||
            e_world_height_at(w, x, z) > e_cell_top(e_world_cell_at(w, cx, cz)) + E_STEP_MAX ||
            !e_ai__spawn_place(ai, w, view, x, z, E_FX(2)) ||
            !e_ai__place_free(e, x, z, E_FX(2), E_FX(4))) {
            continue;
        }
        heading = (e_angle)(e_ai__rand_below(ai, 4) * E_ANGLE_QUARTER);
        if (type < 0) {
            type = e_ai__pick(e, 0, cfg->walker_types, cfg->nwalker_types);
        }
        i = e_actor_spawn(e, type, x, z, heading, E_CTRL_AI, flags);
        if (i >= 0) {
            e_actor_get(e, i)->brain.arg = E_AI_URGENT;
        }
        return i;
    }
    return -1;
}

/* 1 when an actor may be added without taking the slots kept free, if need be after
 * removing a hidden walker of the spawner. */
static int e_ai_room(e_engine *e, const e_view *view)
{
    struct e_ai *ai = e_ai__module(e);
    int i, n = e_actor_capacity(e);
    if (n - e_actor_count(e) > ai->cfg->free_actors) {
        return 1;
    }
    for (i = 0; i < n; i++) {
        const e_actor *a = e_actor_get(e, i);
        if ((e_ai_owns_walker(a) || e_ai_owns_corpse(a)) &&
            e_ai__hidden(ai, view, a->body.x, a->body.y, a->body.z, E_FX(2))) {
            e_actor_remove(e, i);
            ai->hidden[i] = 0;
            break;
        }
    }
    return n - e_actor_count(e) > ai->cfg->free_actors;
}

int e_ai_spawn_walker(e_engine *e, int type, uint8_t flags)
{
    const struct e_ai *ai = e_ai__module(e);
    e_view view;
    if (ai == NULL || !ai->enabled || type < 0) {
        return -1;
    }
    e_ai_view(e, &view);
    return e_ai_room(e, &view) ? e_ai_bring_walker(e, &view, type, flags) : -1;
}

/* The free vehicle slots. */
static int e_ai_free_vehicles(e_engine *e)
{
    const e_play *p = e_engine_play(e);
    int i, n = 0;
    for (i = 0; i < e_play__nvehicles(p); i++) {
        n += !(p->vehicles->items[i].flags & E_VEHICLE_ACTIVE);
    }
    return n;
}

int e_ai_spawn_driver(e_engine *e, int vehicle_type, int actor_type, uint8_t flags)
{
    const struct e_ai *ai = e_ai__module(e);
    e_view view;
    if (ai == NULL || !ai->enabled || ai->traffic == NULL || vehicle_type < 0 ||
        actor_type < 0) {
        return -1;
    }
    e_ai_view(e, &view);
    if (e_ai_free_vehicles(e) <= ai->traffic->cfg->free_vehicles || !e_ai_room(e, &view)) {
        return -1;
    }
    return ai->traffic->ops->bring(e, &view, vehicle_type, actor_type, flags);
}

/* Removes the walkers and corpses of the spawner that are far or hidden for too
 * long. */
static void e_ai_despawn_actors(e_engine *e, const e_view *view)
{
    struct e_ai *ai = e_ai__module(e);
    const e_ai_config *cfg = ai->cfg;
    int i, n = e_actor_capacity(e);
    for (i = 0; i < n; i++) {
        const e_actor *a = e_actor_get(e, i);
        int hidden;
        if (e_ai_owns_corpse(a)) {
            /* Corpses: after corpse_time, sooner when hidden and far. */
            hidden = e_ai__hidden(ai, view, a->body.x, a->body.y, a->body.z, E_FX(2));
            (void)e_ai__hidden_too_long(&ai->hidden[i], hidden, cfg->hidden_limit);
            if (a->dead_time >= E_ACTOR_DEAD_TICKS(cfg->corpse_time) ||
                ai->hidden[i] >= cfg->corpse_hidden_limit ||
                e_ai__too_far(ai, e_engine_world(e), view, a->body.x, a->body.z)) {
                e_actor_remove(e, i);
                ai->hidden[i] = 0;
            }
            continue;
        }
        if (!e_ai_owns_walker(a)) {
            ai->hidden[i] = 0;
            continue;
        }
        hidden = e_ai__hidden(ai, view, a->body.x, a->body.y, a->body.z, E_FX(2));
        if (e_ai__hidden_too_long(&ai->hidden[i], hidden, cfg->hidden_limit) ||
            e_ai__too_far(ai, e_engine_world(e), view, a->body.x, a->body.z)) {
            e_actor_remove(e, i);
            ai->hidden[i] = 0;
        }
    }
}

static void e_ai_spawner(e_engine *e)
{
    struct e_ai *ai = e_ai__module(e);
    const e_ai_config *cfg = ai->cfg;
    const e_traffic *traffic = ai->traffic;
    e_view view;
    e_ai_census c;
    int i, n = e_actor_capacity(e), budget, reserved = 0, target, excess;

    e_ai_view(e, &view);

    /* Despawn: too far, or hidden for too long. */
    if (traffic != NULL) {
        traffic->ops->despawn(e, &view);
    }
    e_ai_despawn_actors(e, &view);

    /* Budgets: what the spawner may own. Room is kept for the drivers, all of
     * them once a vehicle could spawn. */
    e_ai_count(e, &c);
    budget = n - cfg->free_actors - c.non_ai;
    if (traffic != NULL) {
        reserved = traffic->spawned ? traffic->cfg->vehicles : c.vehicles;
    }
    target = budget - reserved;
    target = target < cfg->walkers ? target : cfg->walkers;

    /* Too many walkers (vehicles came): drop one hidden one per run. */
    excess = c.walkers - target;
    for (i = 0; i < n && excess > 0; i++) {
        const e_actor *a = e_actor_get(e, i);
        if (e_ai_owns_walker(a) &&
            e_ai__hidden(ai, &view, a->body.x, a->body.y, a->body.z, E_FX(2))) {
            e_actor_remove(e, i);
            ai->hidden[i] = 0;
            break;
        }
    }

    /* Spawn. */
    if (traffic != NULL && traffic->ops->spawn(e, &view, &c)) {
        e_ai_count(e, &c);
    }
    if (c.walkers < target && c.free_actors > cfg->free_actors) {
        (void)e_ai_bring_walker(e, &view, -1, 0);
    }
}

/* ------------------------------------------------------------------------- */
/* Frame                                                                     */
/* ------------------------------------------------------------------------- */

/* One decision for round-robin slot `slot` (actors first, then vehicles); 1
 * when a brain thought. */
static int e_ai_think_slot(e_engine *e, int slot)
{
    const struct e_ai *ai = e_ai__module(e);
    int nactors = e_actor_capacity(e);
    if (slot < nactors) {
        e_actor *a = e_actor_get(e, slot);
        if (!e_ai_is_walker(a)) {
            return 0;
        }
        e_ai_think(e, a);
        return 1;
    }
    return ai->traffic->ops->think(e, slot - nactors);
}

void e_ai_update(e_engine *e, e_fx dt)
{
    struct e_ai *ai = e_ai__module(e);
    const e_ai_config *cfg;
    const e_play *p;
    int i, n, slots, urgent = 0, thought = 0, checked;

    if (ai == NULL || !ai->enabled) {
        return;
    }
    cfg = ai->cfg;
    ai->time += (uint32_t)e_fxmax(dt, 0);
    ai->frame++;

    if (ai->frame % cfg->spawn_period == 0) {
        e_ai_spawner(e);
    }

    e_ai__threats_update(e);
    e_ai__path_update(e);

    /* Reflex and urgent decisions. */
    p = e_engine_play(e);
    n = e_play__nactors(p);
    for (i = 0; i < n; i++) {
        e_actor *a = &p->actors->items[i];
        if (!e_ai_is_walker(a)) {
            continue;
        }
        e_ai__reflex(e, a, &ai->walkers[i]);
        if ((a->brain.arg & E_AI_URGENT) && urgent < cfg->urgent_per_frame) {
            e_ai_think(e, a);
            urgent++;
        }
    }

    /* Round robin. */
    slots = n + (ai->traffic != NULL ? e_play__nvehicles(p) : 0);
    for (checked = 0; checked < slots && thought < cfg->thinks_per_frame; checked++) {
        int slot = ai->cursor;
        ai->cursor = (uint16_t)(slot + 1 >= slots ? 0 : slot + 1);
        ai->pass = (uint8_t)(ai->pass + (slot + 1 >= slots));
        /* A walker nobody sees decides half as often. */
        if (slot < n && ai->hidden[slot] > 0 && ((ai->pass + slot) & 1)) {
            continue;
        }
        thought += e_ai_think_slot(e, slot);
    }
}

void e_ai_alert(e_engine *e, e_fx x, e_fx z, e_fx radius)
{
    const struct e_ai *ai = e_ai__module(e);
    int i, n = e_actor_capacity(e);
    if (ai == NULL) {
        return;
    }
    if (ai->traffic != NULL) {
        ai->traffic->ops->alert(e, x, z, radius);
    }
    for (i = 0; i < n; i++) {
        e_actor *a = e_actor_get(e, i);
        if (!e_ai_is_walker(a) || (ai->walkers[i].flags & E_AI_ORDER_CALM) ||
            !e_ai__within(a->body.x, a->body.z, x, z, radius)) {
            continue;
        }
        e_ai__flee_until(ai, &a->brain, ai->cfg->alert_flee_time);
        a->brain.target_x = x;
        a->brain.target_z = z;
        a->brain.arg = (uint8_t)(a->brain.arg | E_AI_ALERTED | E_AI_URGENT);
    }
}

int e_ai_order(e_engine *e, int actor, int kind, e_fx x, e_fx z, int target, unsigned flags)
{
    struct e_ai *ai = e_ai__module(e);
    e_actor *a = e_actor_get(e, actor);
    e_ai_walker *w;
    const int aimed = kind == E_AI_ORDER_FOLLOW || kind == E_AI_ORDER_ATTACK;
    if (ai == NULL || !e_actor_alive(a) || a->ctrl != E_CTRL_AI || kind < E_AI_ORDER_WANDER ||
        kind > E_AI_ORDER_ATTACK || (aimed && e_actor_get(e, target) == NULL)) {
        return 0;
    }
    if (kind == E_AI_ORDER_ATTACK) {
        if (ai->cfg->attack_range == NULL || target == actor) {
            return 0;
        }
        flags |= E_AI_ORDER_RUN | E_AI_ORDER_ANYWHERE | E_AI_ORDER_CALM;
    }
    w = &ai->walkers[actor];
    memset(w, 0, sizeof(*w));
    w->order = (uint8_t)kind;
    w->flags = (uint8_t)flags;
    w->x = x;
    w->z = z;
    w->cx = -1;
    w->target = (int8_t)(aimed ? target : -1);
    a->intent.buttons = (uint16_t)(a->intent.buttons & ~(unsigned)ai->cfg->attack_buttons);
    a->brain.arg = (uint8_t)(a->brain.arg & ~E_AI_AIMING);
    if (!(a->flags & E_ACTOR_IN_VEHICLE) && a->brain.mode != E_AI_WALK_NEW) {
        a->brain.mode = E_AI_WALK_GO;
        a->brain.arg |= E_AI_URGENT;
    }
    return 1;
}

int e_ai_order_state(e_engine *e, int actor)
{
    const struct e_ai *ai = e_ai__module(e);
    return ai != NULL && e_actor_get(e, actor) != NULL ? ai->walkers[actor].state
                                                       : E_AI_ORDER_BUSY;
}

int e_ai_order_kind(e_engine *e, int actor)
{
    const struct e_ai *ai = e_ai__module(e);
    return ai != NULL && e_actor_get(e, actor) != NULL ? ai->walkers[actor].order
                                                       : E_AI_ORDER_WANDER;
}

int e_ai_order_target(e_engine *e, int actor)
{
    const struct e_ai *ai = e_ai__module(e);
    if (ai == NULL || e_actor_get(e, actor) == NULL ||
        (ai->walkers[actor].order != E_AI_ORDER_FOLLOW &&
         ai->walkers[actor].order != E_AI_ORDER_ATTACK)) {
        return -1;
    }
    return ai->walkers[actor].target;
}

void e_ai_clear(e_engine *e)
{
    struct e_ai *ai = e_ai__module(e);
    int i, n = e_actor_capacity(e);
    if (ai == NULL) {
        return;
    }
    if (ai->traffic != NULL) {
        ai->traffic->ops->clear(e);
    }
    for (i = 0; i < n; i++) {
        const e_actor *a = e_actor_get(e, i);
        if (e_ai_owns_walker(a) || e_ai_owns_corpse(a)) {
            e_actor_remove(e, i);
        }
        ai->hidden[i] = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Module                                                                    */
/* ------------------------------------------------------------------------- */

void e_ai_reset(e_engine *e)
{
    struct e_ai *ai = e_ai__module(e);
    if (ai == NULL) {
        return;
    }
    memset(ai->hidden, 0, (size_t)e_actor_capacity(e));
    ai->rng = ai->seed;
    ai->time = 0;
    ai->frame = 0;
    ai->cursor = 0;
    ai->pass = 0;
    ai->nthreats = 0;
    ai->path.owner = -1;
    memset(ai->walkers, 0, (size_t)e_actor_capacity(e) * sizeof(*ai->walkers));
    if (ai->traffic != NULL) {
        ai->traffic->ops->reset(e);
    }
}

void e_ai_seed(e_engine *e, uint32_t seed)
{
    struct e_ai *ai = e_ai__module(e);
    if (ai == NULL) {
        return;
    }
    ai->seed = seed != 0 ? seed : ai->cfg->seed;
    ai->rng = ai->seed;
}

void e_ai_set_enabled(e_engine *e, int enabled)
{
    struct e_ai *ai = e_ai__module(e);
    if (ai != NULL) {
        ai->enabled = (uint8_t)(enabled != 0);
    }
}

/* Pedestrians flee from a death and from a vehicle that hurt one of them. */
static void e_ai_react(e_engine *e, const e_play_event *ev)
{
    const struct e_ai *ai = e_ai__module(e);
    const e_actor *a;
    e_fx radius;
    if (ev->kind == E_PLAY_ACTOR_SPAWNED) {
        memset(&ai->walkers[ev->actor], 0, sizeof(ai->walkers[0]));
        return;
    }
    if (ev->kind == E_PLAY_ACTOR_REMOVING) {
        /* Nobody follows or attacks whoever takes the slot next. */
        int i;
        for (i = 0; i < e_actor_capacity(e); i++) {
            if (ai->walkers[i].target == ev->actor) {
                ai->walkers[i].target = -1;
            }
        }
        return;
    }
    if (ev->kind == E_PLAY_VEHICLE_LEFT) {
        /* Thrown out of its vehicle: it runs from it. */
        e_actor *d = e_actor_get(e, ev->actor);
        if (e_actor_alive(d) && d->ctrl == E_CTRL_AI &&
            ai->walkers[ev->actor].order == E_AI_ORDER_WANDER) {
            const e_vehicle *v = &e_engine_play(e)->vehicles->items[ev->vehicle];
            e_ai__flee_until(ai, &d->brain, ai->cfg->flee_time);
            d->brain.target_x = v->body.x;
            d->brain.target_z = v->body.z;
            d->brain.arg |= E_AI_ALERTED | E_AI_URGENT;
        }
        return;
    }
    if (ev->kind != E_PLAY_ACTOR_DIED && ev->kind != E_PLAY_VEHICLE_HIT) {
        return;
    }
    a = e_actor_get(e, ev->actor);
    if (ev->kind == E_PLAY_VEHICLE_HIT && !e_actor_alive(a)) {
        return;     /* the death alerted already */
    }
    radius = ev->kind == E_PLAY_ACTOR_DIED ? ai->cfg->death_alarm_radius
                                           : ai->cfg->hit_alarm_radius;
    e_ai_alert(e, a->body.x, a->body.z, radius);
}

int e_ai_pick_type(e_engine *e, int vehicles, const e_type_pool *pool)
{
    if (e_ai__module(e) == NULL || pool->npicks == 0) {
        return -1;
    }
    return e_ai__pick(e, vehicles, pool->picks, pool->npicks);
}

static int e_ai_pick_list(e_engine *e, int vehicles, const uint8_t *list, int n)
{
    return e_ai__pick(e, vehicles, list, n);
}

static const e_ai_ops e_ai_module_ops = { e_ai_react, e_ai_reset, e_ai_update, e_ai_order,
                                            e_ai_order_state, e_ai_order_kind,
                                            e_ai_pick_list };

int e_ai_init(e_engine *e, const e_ai_config *cfg)
{
    e_play *p = e_engine_play(e);
    e_arena *arena = e_mem_persistent();
    struct e_ai *ai;
    size_t mark;
    int i;

    if (cfg == NULL || p->actors == NULL || p->ai != NULL || e_mem_is_sealed() ||
        cfg->walker_types == NULL ||
        cfg->nwalker_types == 0 || cfg->spawn_period == 0 ||
        cfg->spawn_max_dist <= cfg->spawn_min_dist || cfg->thinks_per_frame == 0 ||
        cfg->ahead_cells == 0 || cfg->seed == 0) {
        return 0;
    }
    for (i = 0; i < cfg->nwalker_types; i++) {
        if (cfg->walker_types[i] >= p->actors->cfg->ntypes) {
            return 0;
        }
    }
    mark = e_arena_mark(arena);
    ai = E_ARENA_NEW(arena, struct e_ai, 1);
    if (ai != NULL) {
        memset(ai, 0, sizeof(*ai));
        ai->hidden = E_ARENA_NEW(arena, uint8_t, p->actors->cfg->capacity);
    }
    if (ai != NULL && ai->hidden != NULL) {
        ai->walkers = E_ARENA_NEW(arena, e_ai_walker, p->actors->cfg->capacity);
    }
    if (ai == NULL || ai->hidden == NULL || ai->walkers == NULL) {
        e_arena_reset_to(arena, mark);
        return 0;
    }
    ai->cfg = cfg;
    ai->seed = cfg->seed;
    ai->enabled = 1;
    p->ai = ai;
    p->ai_ops = &e_ai_module_ops;
    e_ai_reset(e);
    return 1;
}
