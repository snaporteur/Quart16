/*
 * e_actor.c - actors (e_actor.h): the pool, spawning and removing, the player,
 * the movement shared by every controller, health, death and drawing.
 */
#include "e_play_internal.h"
#include "e_memory.h"
#include "e_play_math.h"

#include <string.h>

/* The module, or NULL when e_actors_init was not called. */
static e_actors *e_act_module(e_engine *e)
{
    return e_engine_play(e)->actors;
}

/* ------------------------------------------------------------------------- */
/* Module and pool                                                           */
/* ------------------------------------------------------------------------- */

int e_actors_init(e_engine *e, const e_actors_config *cfg)
{
    e_play *p = e_engine_play(e);
    e_arena *arena = e_mem_persistent();
    e_actors *m;
    size_t mark;
    int i;

    if (cfg == NULL || p->actors != NULL || e_mem_is_sealed() || cfg->types == NULL ||
        cfg->ntypes == 0 || cfg->capacity == 0 || cfg->capacity > E_MAX_ACTORS ||
        !e_play__pools_ok(cfg->pools, cfg->npools, cfg->ntypes)) {
        return 0;
    }
    for (i = 0; i < cfg->ntypes; i++) {
        const e_actor_type *t = &cfg->types[i];
        if (t->half_w <= 0 || t->height <= 0 || t->anim_wrap <= 0 || t->max_health == 0) {
            return 0;
        }
    }
    mark = e_arena_mark(arena);
    m = E_ARENA_NEW(arena, e_actors, 1);
    if (m != NULL) {
        m->items = E_ARENA_NEW(arena, e_actor, cfg->capacity);
    }
    if (m == NULL || m->items == NULL) {
        e_arena_reset_to(arena, mark);
        return 0;
    }
    m->cfg = cfg;
    p->actors = m;
    e_actors_reset(e);
    return 1;
}

void e_actors_reset(e_engine *e)
{
    e_actors *m = e_act_module(e);
    int i;
    if (m == NULL) {
        return;
    }
    memset(m->items, 0, sizeof(e_actor) * m->cfg->capacity);
    for (i = 0; i < m->cfg->capacity; i++) {
        m->items[i].vehicle = -1;
    }
    m->clock = 0;
    m->player = -1;
}

e_actor *e_actor_get(e_engine *e, int index)
{
    const e_actors *m = e_act_module(e);
    if (m == NULL || index < 0 || index >= m->cfg->capacity) {
        return NULL;
    }
    return &m->items[index];
}

int e_actor_index(e_engine *e, const e_actor *a)
{
    const e_actors *m = e_act_module(e);
    E_ASSERT(m != NULL && a >= m->items && a < m->items + m->cfg->capacity);
    return (int)(a - m->items);
}

int e_actor_count(e_engine *e)
{
    const e_actors *m = e_act_module(e);
    int i, n = 0;
    for (i = 0; i < e_actor_capacity(e); i++) {
        n += (m->items[i].flags & E_ACTOR_ACTIVE) != 0;
    }
    return n;
}

int e_actor_capacity(e_engine *e)
{
    return e_play__nactors(e_engine_play(e));
}

const e_actor_type *e_actor_type_of(e_engine *e, const e_actor *a)
{
    const e_actors *m = e_act_module(e);
    E_ASSERT(m != NULL && a->type < m->cfg->ntypes);
    return e_play__actor_type(m, a);
}

int e_actor_spawn(e_engine *e, int type, e_fx x, e_fx z, e_angle heading, uint8_t ctrl,
                  uint8_t flags)
{
    e_actors *m = e_act_module(e);
    int i;
    if (m == NULL || type < 0 || type >= m->cfg->ntypes) {
        return -1;
    }
    for (i = 0; i < m->cfg->capacity; i++) {
        e_actor *a = &m->items[i];
        if (a->flags & E_ACTOR_ACTIVE) {
            continue;
        }
        memset(a, 0, sizeof(*a));
        if (ctrl == E_CTRL_PLAYER) {
            ctrl = E_CTRL_NONE;  /* e_actor_set_player hands out the controls */
        }
        a->flags = (uint8_t)(flags | E_ACTOR_ACTIVE);
        a->ctrl = ctrl;
        a->default_ctrl = ctrl;
        a->vehicle = -1;
        a->type = (uint8_t)type;
        a->prefab = m->cfg->types[type].prefab;
        a->health = m->cfg->types[type].max_health;
        a->last_attacker = -1;
        e_actor_place(e, a, x, z, heading);
        e_play__emit(e, E_PLAY_ACTOR_SPAWNED, i, -1, -1, 0);
        return i;
    }
    return -1;
}

int e_actor_remove(e_engine *e, int index)
{
    e_actor *a = e_actor_get(e, index);
    if (a == NULL || !(a->flags & E_ACTOR_ACTIVE) || a->ctrl == E_CTRL_PLAYER) {
        return 0;
    }
    /* The vehicles empty the driver's seat on this event. */
    e_play__emit(e, E_PLAY_ACTOR_REMOVING, index, -1, a->vehicle, 0);
    memset(a, 0, sizeof(*a));
    a->vehicle = -1;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* The player                                                                */
/* ------------------------------------------------------------------------- */

int e_actor_set_player(e_engine *e, int index)
{
    e_actors *m = e_act_module(e);
    e_actor *next = e_actor_get(e, index);
    e_actor *prev;
    int before;
    if (!e_actor_alive(next)) {
        return 0;   /* free slot or corpse: the controls stay where they are */
    }
    before = m->player;
    prev = e_actor_get(e, before);
    if (prev != NULL && prev != next && prev->ctrl == E_CTRL_PLAYER) {
        prev->ctrl = prev->default_ctrl;
        /* Its last input must not keep it walking: its own controller (or
         * none) writes its intent from now on. */
        memset(&prev->intent, 0, sizeof(prev->intent));
    }
    next->ctrl = E_CTRL_PLAYER;
    m->player = (int16_t)index;
    e_play__emit(e, E_PLAY_PLAYER_CHANGED, index, before, next->vehicle, 0);
    return 1;
}

int e_actors_player(e_engine *e)
{
    const e_actors *m = e_act_module(e);
    return m != NULL ? m->player : -1;
}

e_actor *e_actor_player(e_engine *e)
{
    return e_actor_get(e, e_actors_player(e));
}

/* ------------------------------------------------------------------------- */
/* Movement                                                                  */
/* ------------------------------------------------------------------------- */

void e_actor_place(e_engine *e, e_actor *a, e_fx x, e_fx z, e_angle heading)
{
    const e_world *w = e_engine_world(e);
    const e_actor_type *t = e_actor_type_of(e, a);
    const e_fx r = t->half_w;

    /* A footprint that straddles a wall would stand on top of it (the floor
     * under a box is its highest cell): keep it inside the cell of its centre
     * instead, against the wall. */
    if (e_world_floor_under(w, x, z, r) > e_world_height_at(w, x, z) + E_STEP_MAX) {
        e_fx cell_x0 = x & ~(E_CELL_SIZE - 1);
        e_fx cell_z0 = z & ~(E_CELL_SIZE - 1);
        x = e_fxclamp(x, cell_x0 + r, cell_x0 + E_CELL_SIZE - r);
        z = e_fxclamp(z, cell_z0 + r, cell_z0 + E_CELL_SIZE - r);
    }
    a->body.x = x;
    a->body.z = z;
    a->body.half_w = r;
    a->body.height = t->height;
    a->body.y = e_world_floor_under(w, x, z, r);
    a->body.vy = 0;
    a->body.on_ground = 1;
    a->heading = heading;
    a->speed = 0;
}

void e_actor_step(e_engine *e, e_actor *a, const e_intent *in, e_fx dt)
{
    const e_world *w = e_engine_world(e);
    const e_actor_type *t = e_actor_type_of(e, a);
    e_fx move = e_fxclamp(in->move, -E_FX_ONE, E_FX_ONE);
    e_fx turn = e_fxclamp(in->turn, -E_FX_ONE, E_FX_ONE);
    e_vec3 f;

    E_ASSERT(!(a->flags & E_ACTOR_IN_VEHICLE));
    a->anim_time += dt;
    if (a->anim_time >= t->anim_wrap) {
        a->anim_time -= t->anim_wrap;
    }

    /* Turning works in the air too; it does not change the momentum. The step
     * is scaled after the rate * dt product, so turn = +-1 gives exactly
     * +-step. */
    a->heading = (e_angle)(a->heading +
        (e_angle)e_fxmul(turn, e_play_angle_step(t->turn_rate, dt)));

    if (a->body.on_ground) {
        e_fx want = e_fxmul(move, t->walk_speed);
        e_fx step = e_fxmul(t->accel, dt);
        if (in->buttons & E_INTENT_RUN) {
            want = e_fxmul(want, t->run_factor);
        }
        a->speed = e_play_approach(a->speed, want, step);
        if (in->buttons & E_INTENT_JUMP) {
            a->body.vy = t->jump_speed;
        }
    }

    f = e_yaw_forward(a->heading);
    e_world_move_box(w, &a->body, e_fxmul(e_fxmul(f.x, a->speed), dt),
                     e_fxmul(e_fxmul(f.z, a->speed), dt), dt);
}

/* ------------------------------------------------------------------------- */
/* Health and death                                                          */
/* ------------------------------------------------------------------------- */

/* An attacker index as stored: -1 outside the pool. */
static int e_act_attacker(e_engine *e, int attacker)
{
    return attacker >= 0 && attacker < e_actor_capacity(e) ? attacker : -1;
}

int e_actor_damage(e_engine *e, int victim, int amount, int attacker)
{
    e_actor *a = e_actor_get(e, victim);
    if (!e_actor_alive(a) || amount <= 0 || (a->flags & E_ACTOR_IN_VEHICLE)) {
        return 0;
    }
    attacker = e_act_attacker(e, attacker);
    a->last_attacker = (int8_t)attacker;
    if (amount >= a->health) {
        e_actor_kill(e, victim, attacker);
        return 1;
    }
    a->health = (uint8_t)(a->health - amount);
    e_play__emit(e, E_PLAY_ACTOR_HURT, victim, attacker, -1, amount);
    return 0;
}

/* 1 when a body of type t lying from (x, z) along `heading` on floor y stays out
 * of walls: the floor under its middle and its head is at most E_STEP_MAX above
 * y. */
static int e_act_room_to_lie(const e_world *w, const e_actor_type *t, e_fx x, e_fx z, e_fx y,
                             e_angle heading)
{
    e_vec3 f = e_yaw_forward(heading);
    e_fx half = t->corpse_length / 2;
    e_fx top = y + E_STEP_MAX;
    return e_world_floor_under(w, x + e_fxmul(f.x, half), z + e_fxmul(f.z, half), t->half_w) <=
               top &&
           e_world_floor_under(w, x + e_fxmul(f.x, t->corpse_length),
                               z + e_fxmul(f.z, t->corpse_length), t->half_w) <= top;
}

/* Turns a corpse so that it lies in free space: its heading, else back, left
 * or right (kept when none is free). */
static void e_act_lay_down(e_engine *e, e_actor *a)
{
    static const e_angle turns[4] = { 0, E_ANGLE_HALF, E_ANGLE_QUARTER, E_ANGLE_3QUARTER };
    const e_world *w = e_engine_world(e);
    const e_actor_type *t = e_actor_type_of(e, a);
    int i;
    for (i = 0; i < 4; i++) {
        e_angle h = (e_angle)(a->heading + turns[i]);
        if (e_act_room_to_lie(w, t, a->body.x, a->body.z, a->body.y, h)) {
            a->heading = h;
            return;
        }
    }
}

/* e_actor_kill with the cause of death (E_DEATH_*) the event carries. */
static void e_act_die(e_engine *e, int victim, int attacker, int cause)
{
    e_actor *a = e_actor_get(e, victim);
    const e_play *p = e_engine_play(e);
    if (!e_actor_alive(a)) {
        return;
    }
    attacker = e_act_attacker(e, attacker);
    if ((a->flags & E_ACTOR_IN_VEHICLE) && p->vehicles != NULL) {
        /* Thrown out dead beside the vehicle, which loses its driver. */
        p->vehicles->ops->exit(e, a->vehicle);
    }
    a->flags = (uint8_t)(a->flags | E_ACTOR_DEAD);
    a->health = 0;
    a->last_attacker = (int8_t)attacker;
    a->speed = 0;
    a->dead_time = 0;
    memset(&a->intent, 0, sizeof(a->intent));
    e_act_lay_down(e, a);
    e_play__emit(e, E_PLAY_ACTOR_DIED, victim, attacker, -1, cause);
}

void e_actor_kill(e_engine *e, int victim, int attacker)
{
    e_act_die(e, victim, attacker, E_DEATH_KILLED);
}

void e_actor_drown(e_engine *e, int victim)
{
    e_act_die(e, victim, -1, E_DEATH_DROWNED);
}

void e_actor_revive(e_engine *e, int index)
{
    e_actor *a = e_actor_get(e, index);
    if (a == NULL || (a->flags & (E_ACTOR_ACTIVE | E_ACTOR_DEAD)) !=
                         (E_ACTOR_ACTIVE | E_ACTOR_DEAD)) {
        return;
    }
    a->flags = (uint8_t)(a->flags & ~E_ACTOR_DEAD);
    a->health = e_actor_type_of(e, a)->max_health;
    a->dead_time = 0;
    a->last_attacker = -1;
    memset(&a->intent, 0, sizeof(a->intent));
    memset(&a->brain, 0, sizeof(a->brain));
    e_play__emit(e, E_PLAY_ACTOR_REVIVED, index, -1, -1, 0);
}

void e_actors_tick(e_engine *e, e_fx dt)
{
    e_actors *m = e_act_module(e);
    uint32_t before, ticks;
    int i;
    if (m == NULL) {
        return;
    }
    before = E_ACTOR_DEAD_TICKS(m->clock);
    m->clock += (uint32_t)e_fxmax(dt, 0);
    /* Ticks passed this frame (wrap-safe on the 22-bit tick counter). */
    ticks = (E_ACTOR_DEAD_TICKS(m->clock) - before) & (UINT32_MAX >> (E_FX_SHIFT - 6));
    if (ticks == 0) {
        return;
    }
    for (i = 0; i < m->cfg->capacity; i++) {
        e_actor *a = &m->items[i];
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_DEAD)) == (E_ACTOR_ACTIVE | E_ACTOR_DEAD)) {
            uint32_t t = (uint32_t)a->dead_time + ticks;
            a->dead_time = (uint16_t)(t > UINT16_MAX ? UINT16_MAX : t);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Drawing                                                                   */
/* ------------------------------------------------------------------------- */

void e_actors_draw(e_engine *e)
{
    const e_actors *m = e_act_module(e);
    int i;
    for (i = 0; i < e_actor_capacity(e); i++) {
        const e_actor *a = &m->items[i];
        const e_actor_type *t;
        e_vec3 feet;
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE | E_ACTOR_HIDDEN)) !=
            E_ACTOR_ACTIVE) {
            continue;
        }
        /* A cutscene's `player` actor stands in for the player. */
        if (i == m->player && e_cutscene_running(e) && e_cutscene_player(e, NULL, NULL)) {
            continue;
        }
        t = e_play__actor_type(m, a);
        feet = e_v3(a->body.x, a->body.y, a->body.z);
        if (a->flags & E_ACTOR_DEAD) {
            /* The corpse prefab's pivot is at its feet end, the head towards
             * -Z (forward at heading 0): it lies head first along the
             * heading. */
            if (t->corpse_prefab != E_NO_PREFAB) {
                e_draw_prefab(e, t->corpse_prefab, feet, a->heading);
            }
        } else {
            /* A limbed character idles, walks or runs with its speed; any
             * other prefab is drawn whole. */
            e_fx v = e_fxabs(a->speed);
            const char *name = v >= t->anim_run_speed    ? t->anim_run
                               : v >= t->anim_walk_speed ? t->anim_walk
                                                         : t->anim_idle;
            int anim = name != NULL
                           ? e_character_anim(e_engine_world(e)->data, a->prefab, name)
                           : -1;
            e_draw_prefab_anim(e, a->prefab, feet, a->heading, anim, a->anim_time);
        }
    }
}
