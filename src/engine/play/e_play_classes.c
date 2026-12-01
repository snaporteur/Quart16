/*
 * e_play_classes.c - the entity classes of the gameplay modules
 * (e_play_classes.h). A spawner's value is 1 + the index of what it spawned, 0
 * without; E_ENTS_ON: it wants something; E_ENTS_SPENT: its actor died, so it
 * does not spawn again by itself.
 */
#include "e_play_classes.h"
#include "e_play_internal.h"

#define PLAYER_ENT 0

static int cls_of(e_engine *e, int ent)
{
    return e_logic_get_data(e)->ents[ent].cls;
}

static int is_spawner(int cls)
{
    return cls == E_CLASS_NPC_SPAWNER || cls == E_CLASS_VEHICLE_SPAWNER;
}

int e_play_spawned(e_engine *e, int ent)
{
    const int32_t *v = e_logic_value(e, ent);
    return v != NULL && is_spawner(cls_of(e, ent)) ? (int)*v - 1 : -1;
}

/* The spawner of class `cls` in the current scene that holds `index`, or -1. */
static int owner_of(e_engine *e, int cls, int index)
{
    const e_logic_data *d = e_logic_get_data(e);
    const unsigned scene = e_engine_world(e)->data->scene;
    int s;
    if (index < 0) return -1;
    for (s = 0; s < d->nslots; s++) {
        int ent = d->slots[s];
        if (d->ents[ent].cls == cls && d->ents[ent].scene == scene &&
            e_play_spawned(e, ent) == index) {
            return ent;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Spawning                                                                  */
/* ------------------------------------------------------------------------- */

/* Metres to the player, squared. */
static int64_t dist2(e_engine *e, const e_body *b)
{
    const e_actor *p = e_actor_player(e);
    int64_t dx, dz;
    if (p == NULL) return 0;
    dx = (b->x - p->body.x) / E_FX_ONE;
    dz = (b->z - p->body.z) / E_FX_ONE;
    return dx * dx + dz * dz;
}

/* Frees a slot: the AI's actor on foot the farthest from the player. */
static void evict_actor(e_engine *e)
{
    int i, best = -1;
    int64_t far2 = -1;
    for (i = 0; i < e_actor_capacity(e); i++) {
        const e_actor *a = e_actor_get(e, i);
        if (!(a->flags & E_ACTOR_ACTIVE) || (a->flags & E_ACTOR_IN_VEHICLE) ||
            a->ctrl != E_CTRL_AI || !e_actor_can_despawn(a) || dist2(e, &a->body) <= far2) {
            continue;
        }
        far2 = dist2(e, &a->body);
        best = i;
    }
    if (best >= 0) (void)e_actor_remove(e, best);
}

static void evict_vehicle(e_engine *e, const e_vehicle_ops *ops)
{
    const e_vehicles *m = e_engine_play(e)->vehicles;
    int i, best = -1;
    int64_t far2 = -1;
    for (i = 0; i < e_play__nvehicles(e_engine_play(e)); i++) {
        const e_vehicle *v = &m->items[i];
        const e_actor *d = e_actor_get(e, v->driver);
        if (!(v->flags & E_VEHICLE_ACTIVE) || (v->flags & E_VEHICLE_PERSISTENT) ||
            (d != NULL && !e_actor_can_despawn(d)) || dist2(e, &v->body) <= far2) {
            continue;
        }
        far2 = dist2(e, &v->body);
        best = i;
    }
    if (best >= 0) ops->remove(e, best);
}

static int count_free(e_engine *e, int vehicles)
{
    const e_play *p = e_engine_play(e);
    int i, n = vehicles ? e_play__nvehicles(p) : e_play__nactors(p);
    for (i = 0; i < n; i++) {
        unsigned f = vehicles ? p->vehicles->items[i].flags : p->actors->items[i].flags;
        if (!(f & (vehicles ? E_VEHICLE_ACTIVE : E_ACTOR_ACTIVE))) return 1;
    }
    return 0;
}

static void spawn(e_engine *e, int ent)
{
    const e_ent *t = &e_logic_get_data(e)->ents[ent];
    int32_t *value = e_logic_value(e, ent);
    int index = -1;
    if (t->cls == E_CLASS_NPC_SPAWNER) {
        uint8_t ctrl = e_logic_key(e, ent, E_KEY_NPC_AI) ? E_CTRL_AI : E_CTRL_NONE;
        const e_actors_config *cfg = e_engine_play(e)->actors->cfg;
        int type;
        if (!count_free(e, 0)) evict_actor(e);
        if (!count_free(e, 0)) return;   /* nothing is drawn in vain */
        type = e_play__pool_type(e, 0, cfg->pools, cfg->npools, (int)e_logic_key(e, ent, E_KEY_NPC_TYPE),
                       (int)e_logic_key(e, ent, E_KEY_NPC_OBJECT));
        index = e_actor_spawn(e, type, t->pos[0], t->pos[2], t->yaw, ctrl, E_ACTOR_PERSISTENT);
    } else {
        const e_vehicles *m = e_engine_play(e)->vehicles;
        int type;
        if (m == NULL) return;
        if (!count_free(e, 1)) evict_vehicle(e, m->ops);
        if (!count_free(e, 1)) return;
        type = e_play__pool_type(e, 1, m->cfg->pools, m->cfg->npools,
                       (int)e_logic_key(e, ent, E_KEY_VEHICLE_TYPE),
                       (int)e_logic_key(e, ent, E_KEY_VEHICLE_OBJECT));
        index = m->ops->spawn(e, type, t->pos[0], t->pos[2], t->yaw, E_VEHICLE_PERSISTENT);
    }
    if (index < 0) return;   /* full: again next frame */
    *value = index + 1;
    e_play__emit(e, E_PLAY_ENTITY_SPAWNED, t->cls == E_CLASS_NPC_SPAWNER ? index : -1, -1,
                 t->cls == E_CLASS_NPC_SPAWNER ? -1 : index, ent);
    e_logic_fire(e, ent, E_OUT_ON_SPAWN, 0, -1);
}

/* Removes what the spawner holds. */
static void release(e_engine *e, int ent)
{
    int index = e_play_spawned(e, ent);
    e_logic_set_state(e, ent, E_ENTS_ON, 0);
    *e_logic_value(e, ent) = 0;
    if (index < 0) return;
    if (cls_of(e, ent) == E_CLASS_NPC_SPAWNER) {
        (void)e_actor_remove(e, index);
    } else if (e_engine_play(e)->vehicles != NULL) {
        e_engine_play(e)->vehicles->ops->remove(e, index);
    }
}

/* ------------------------------------------------------------------------- */
/* What the modules say                                                      */
/* ------------------------------------------------------------------------- */

/* Fires `output` of every game_events of the current scene. */
static void fire_events(e_engine *e, int output, int32_t value)
{
    const e_logic_data *d = e_logic_get_data(e);
    int i;
    for (i = 1; i < d->nents; i++) {
        if (d->ents[i].cls == E_CLASS_GAME_EVENTS && e_logic_live(e, i)) {
            e_logic_fire(e, i, output, value, -1);
        }
    }
}

static void react(e_engine *e, const e_play_event *ev)
{
    const int player = e_actors_player(e);
    const int is_player = ev->actor >= 0 && ev->actor == player;
    int ent;
    switch (ev->kind) {
    case E_PLAY_ACTOR_DIED:
        if (is_player) e_logic_fire(e, PLAYER_ENT, E_OUT_ON_DEATH, 0, PLAYER_ENT);
        ent = owner_of(e, E_CLASS_NPC_SPAWNER, ev->actor);
        if (ent >= 0) {
            e_logic_set_state(e, ent, E_ENTS_ON, E_ENTS_SPENT);
            e_logic_fire(e, ent, E_OUT_ON_DEATH, 0, ev->other == player ? PLAYER_ENT : -1);
        }
        fire_events(e, E_OUT_ON_ACTOR_DIED, 0);
        if (!is_player && ev->other >= 0 && ev->other == player) {
            fire_events(e, E_OUT_ON_PLAYER_KILL, 0);
        }
        break;
    case E_PLAY_ACTOR_HURT:
        if (is_player) e_logic_fire(e, PLAYER_ENT, E_OUT_ON_HURT, ev->value, PLAYER_ENT);
        break;
    case E_PLAY_ACTOR_REVIVED:
        if (is_player) e_logic_fire(e, PLAYER_ENT, E_OUT_ON_REVIVED, 0, PLAYER_ENT);
        break;
    case E_PLAY_ACTOR_REMOVING:
        ent = owner_of(e, E_CLASS_NPC_SPAWNER, ev->actor);
        if (ent >= 0) {
            *e_logic_value(e, ent) = 0;
            e_logic_set_state(e, ent, E_ENTS_ON, 0);
        }
        break;
    case E_PLAY_VEHICLE_REMOVING:
        ent = owner_of(e, E_CLASS_VEHICLE_SPAWNER, ev->vehicle);
        if (ent >= 0) {
            *e_logic_value(e, ent) = 0;
            e_logic_set_state(e, ent, E_ENTS_ON, 0);
        }
        break;
    case E_PLAY_VEHICLE_ENTERED:
        if (is_player) {
            e_logic_fire(e, PLAYER_ENT, E_OUT_ON_ENTER_VEHICLE, 0, PLAYER_ENT);
            ent = owner_of(e, E_CLASS_VEHICLE_SPAWNER, ev->vehicle);
            if (ent >= 0) e_logic_fire(e, ent, E_OUT_ON_ENTERED, 0, PLAYER_ENT);
        }
        break;
    case E_PLAY_VEHICLE_LEFT:
        if (is_player) e_logic_fire(e, PLAYER_ENT, E_OUT_ON_LEAVE_VEHICLE, 0, PLAYER_ENT);
        break;
    case E_PLAY_PLAYER_CHANGED:
        if (ev->other != ev->actor) e_logic_teleported(e);
        break;
    case E_PLAY_VEHICLE_HIT:
        fire_events(e, E_OUT_ON_VEHICLE_HIT, 0);
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* The set                                                                   */
/* ------------------------------------------------------------------------- */

static void set_init(e_engine *e)
{
    e_engine_play(e)->logic_react = react;
}

static int player_input(e_engine *e, const e_ent_msg *m)
{
    const int me = e_actors_player(e);
    e_actor *a = e_actor_get(e, me);
    int max;
    if (m->input != E_IN_HURT && m->input != E_IN_HEAL && m->input != E_IN_DIE) return 0;
    if (!e_actor_alive(a)) return 1;
    switch (m->input) {
    case E_IN_HURT:
        (void)e_actor_damage(e, me, (int)m->param, -1);
        break;
    case E_IN_HEAL:
        max = e_actor_type_of(e, a)->max_health;
        if (m->param > 0) {
            a->health = (uint8_t)(m->param > max - a->health ? max : a->health + m->param);
        }
        break;
    default:
        e_actor_kill(e, me, -1);
        break;
    }
    return 1;
}

/* The orders of an npc_spawner to its actor. Returns 0 for another input. */
static int npc_input(e_engine *e, int ent, const e_ent_msg *m)
{
    const e_play *p = e_engine_play(e);
    const int index = e_play_spawned(e, ent);
    e_actor *a = e_actor_get(e, index);
    unsigned flags = 0;
    int kind, target = -1;
    e_fx x = 0, z = 0;

    switch (m->input) {
    case E_IN_GO_TO: kind = E_AI_ORDER_GOTO; break;
    case E_IN_FOLLOW: kind = E_AI_ORDER_FOLLOW; break;
    case E_IN_FLEE_FROM: kind = E_AI_ORDER_FLEE; break;
    case E_IN_STAY: kind = E_AI_ORDER_STAY; break;
    case E_IN_ATTACK: kind = E_AI_ORDER_ATTACK; break;
    case E_IN_WANDER: kind = E_AI_ORDER_WANDER; break;
    default: return 0;
    }
    if (p->ai == NULL || !e_actor_alive(a)) return 1;
    if (kind != E_AI_ORDER_STAY && kind != E_AI_ORDER_WANDER) {
        /* Where the entity of the parameter is: its actor, or itself. */
        const e_logic_data *d = e_logic_get_data(e);
        const e_actor *t;
        if (m->param < 0 || m->param >= d->nents) return 1;
        target = m->param == PLAYER_ENT ? e_actors_player(e) : e_play_spawned(e, (int)m->param);
        t = cls_of(e, (int)m->param) == E_CLASS_VEHICLE_SPAWNER ? NULL : e_actor_get(e, target);
        x = t != NULL ? t->body.x : d->ents[m->param].pos[0];
        z = t != NULL ? t->body.z : d->ents[m->param].pos[2];
        if (t == NULL && (kind == E_AI_ORDER_FOLLOW || kind == E_AI_ORDER_ATTACK)) return 1;
    }
    if (e_logic_key(e, ent, E_KEY_NPC_RUN)) flags |= E_AI_ORDER_RUN;
    if (e_logic_key(e, ent, E_KEY_NPC_CALM)) flags |= E_AI_ORDER_CALM;
    if (kind == E_AI_ORDER_FOLLOW) flags |= E_AI_ORDER_ANYWHERE;
    if (a->ctrl == E_CTRL_NONE) {
        a->ctrl = a->default_ctrl = E_CTRL_AI;
    }
    (void)p->ai_ops->order(e, index, kind, x, z, target, flags);
    return 1;
}

static int set_input(e_engine *e, int ent, const e_ent_msg *m)
{
    int cls = cls_of(e, ent);
    if (cls == E_CLASS_PLAYER) return player_input(e, m);
    if (!is_spawner(cls)) return 0;
    if (m->input == E_IN_SPAWN) {
        if (e_play_spawned(e, ent) >= 0 && !(e_logic_state(e, ent) & E_ENTS_SPENT)) {
            return 1;   /* it already has one */
        }
        release(e, ent);
        e_logic_set_state(e, ent, E_ENTS_SPENT, E_ENTS_ON);
    } else if (m->input == E_IN_REMOVE) {
        release(e, ent);
        e_logic_set_state(e, ent, 0, E_ENTS_SPENT);
    } else {
        return cls == E_CLASS_NPC_SPAWNER && npc_input(e, ent, m);
    }
    return 1;
}

/* Tells when the actor of an npc_spawner has arrived, or when the one it attacks is
 * dead: it then stays. */
static void npc_arrived(e_engine *e, int ent)
{
    int out;
    const e_play *p = e_engine_play(e);
    const int index = e_play_spawned(e, ent);
    const e_actor *a = e_actor_get(e, index);
    if (p->ai == NULL || !e_actor_alive(a) || a->ctrl != E_CTRL_AI ||
        p->ai_ops->order_state(e, index) != E_AI_ORDER_DONE) {
        return;
    }
    out = p->ai_ops->order_kind(e, index) == E_AI_ORDER_ATTACK ? E_OUT_ON_TARGET_DEAD
                                                               : E_OUT_ON_ARRIVED;
    (void)p->ai_ops->order(e, index, E_AI_ORDER_STAY, 0, 0, -1,
                           e_logic_key(e, ent, E_KEY_NPC_CALM) ? E_AI_ORDER_CALM : 0);
    e_logic_fire(e, ent, out, 0, -1);
}

static int set_event(e_engine *e, int ent, int event, int32_t arg)
{
    int cls = cls_of(e, ent);
    if (is_spawner(cls)) {
        unsigned s = e_logic_state(e, ent);
        if (event == E_ENT_EV_ENTER) {
            int aut = (int)e_logic_key(e, ent, cls == E_CLASS_NPC_SPAWNER
                                                   ? (int)E_KEY_NPC_AUTO
                                                   : (int)E_KEY_VEHICLE_AUTO);
            *e_logic_value(e, ent) = 0;   /* nothing follows from another scene */
            if (aut && !(s & E_ENTS_SPENT)) e_logic_set_state(e, ent, 0, E_ENTS_ON);
        } else if (event == E_ENT_EV_LEAVE) {
            release(e, ent);
        }
        return 1;
    }
    if (cls == E_CLASS_TRIGGER_HURT) {
        int32_t *value = e_logic_value(e, ent);
        if (event == E_ENT_EV_TOUCH) {
            *value = e_logic_key(e, ent, E_KEY_HURT_INTERVAL);
        } else if (event == E_ENT_EV_INSIDE) {
            *value -= arg;
            if (*value <= 0) {
                e_ent_msg m;
                *value = e_logic_key(e, ent, E_KEY_HURT_INTERVAL);
                m.input = E_IN_HURT;
                m.param = e_logic_key(e, ent, E_KEY_HURT_DAMAGE);
                m.activator = m.caller = ent;
                (void)player_input(e, &m);
            }
        }
        return 1;
    }
    return 0;
}

/* How far above or below the feet an item may lie. */
#define PICKUP_HEIGHT E_FX_FRAC(3, 2)
/* An item that was taken is neither seen nor touched. */
#define PICKUP_TAKEN (E_ENTS_SPENT | E_ENTS_HIDDEN | E_ENTS_NOT_SOLID)

static void pickup_update(e_engine *e, int ent, e_fx dt)
{
    const e_ent *t = &e_logic_get_data(e)->ents[ent];
    const e_actor *p = e_actor_player(e);
    const e_fx r = e_logic_key(e, ent, E_KEY_PICKUP_RADIUS);
    int32_t *value = e_logic_value(e, ent);
    int64_t dx, dz;
    if (e_logic_state(e, ent) & E_ENTS_SPENT) {
        if (e_logic_key(e, ent, E_KEY_PICKUP_RESPAWN) > 0 && (*value -= dt) <= 0) {
            e_logic_set_state(e, ent, PICKUP_TAKEN, 0);
        }
        return;
    }
    if (!e_logic_live(e, ent) || !e_actor_alive(p) || (p->flags & E_ACTOR_IN_VEHICLE)) return;
    dx = (int64_t)p->body.x - t->pos[0];
    dz = (int64_t)p->body.z - t->pos[2];
    if (dx * dx + dz * dz > (int64_t)r * r || t->pos[1] - p->body.y > PICKUP_HEIGHT ||
        p->body.y - t->pos[1] > PICKUP_HEIGHT) {
        return;
    }
    *value = e_logic_key(e, ent, E_KEY_PICKUP_RESPAWN);
    e_logic_set_state(e, ent, 0, PICKUP_TAKEN);
    e_play__emit(e, E_PLAY_PICKUP_TAKEN, e_actors_player(e), -1, -1, ent);
    e_logic_fire(e, ent, E_OUT_ON_TAKEN, 0, PLAYER_ENT);
}

static void set_update(e_engine *e, e_fx dt)
{
    const e_logic_data *d = e_logic_get_data(e);
    int s;
    for (s = 0; s < d->nslots; s++) {
        int ent = d->slots[s];
        if (d->ents[ent].cls == E_CLASS_ITEM_PICKUP) pickup_update(e, ent, dt);
        if (d->ents[ent].cls == E_CLASS_NPC_SPAWNER && e_play_spawned(e, ent) >= 0) {
            npc_arrived(e, ent);
        }
        if (is_spawner(d->ents[ent].cls) && e_logic_live(e, ent) &&
            (e_logic_state(e, ent) & E_ENTS_ON) && e_play_spawned(e, ent) < 0) {
            spawn(e, ent);
        }
    }
}

const e_class_set e_play_classes = { set_init, set_input, set_event, set_update };
