/*
 * e_logic.c - entities, their messages and the loadgroups (e_logic.h).
 */
#include "e_logic_internal.h"
#include "e_memory.h"

#include <string.h>

/* Not here for now: not drawn, not touched, deaf. */
#define LOGIC_GONE (E_ENTS_ABSENT | E_ENTS_KILLED)

/* ------------------------------------------------------------------------- */
/* Entities                                                                  */
/* ------------------------------------------------------------------------- */

static int logic_valid(const e_logic *l, int ent)
{
    return l != NULL && ent >= 0 && ent < l->data->nents;
}

const e_logic_data *e_logic_get_data(e_engine *e)
{
    const e_logic *l = e_logic__get(e);
    return l != NULL ? l->data : NULL;
}

unsigned e_logic_state(e_engine *e, int ent)
{
    const e_logic *l = e_logic__get(e);
    return logic_valid(l, ent) ? l->state[ent] : 0u;
}

void e_logic_set_state(e_engine *e, int ent, unsigned clear, unsigned set)
{
    e_logic *l = e_logic__get(e);
    if (logic_valid(l, ent)) l->state[ent] = (uint8_t)((l->state[ent] & ~clear) | set);
}

int32_t e_logic_key(e_engine *e, int ent, int key)
{
    const e_logic *l = e_logic__get(e);
    return logic_valid(l, ent) ? l->data->keys[l->data->ents[ent].first_key + key] : 0;
}

int32_t *e_logic_value(e_engine *e, int ent)
{
    e_logic *l = e_logic__get(e);
    if (!logic_valid(l, ent) || l->data->ents[ent].slot == E_LOGIC_NONE) return NULL;
    return &l->values[l->data->ents[ent].slot];
}

/* Loaded, not killed, and in the current scene or in none. */
static int logic_here(e_engine *e, const e_logic *l, int ent)
{
    unsigned scene = l->data->ents[ent].scene;
    return !(l->state[ent] & LOGIC_GONE) &&
           (scene == E_ENT_NO_SCENE || scene == e_engine_world(e)->data->scene);
}

int e_logic_live(e_engine *e, int ent)
{
    const e_logic *l = e_logic__get(e);
    return logic_valid(l, ent) && logic_here(e, l, ent) && !(l->state[ent] & E_ENTS_DISABLED);
}

/* Back to its initial state; ABSENT is kept. */
static void logic_reset_ent(e_engine *e, e_logic *l, int ent)
{
    const e_ent *t = &l->data->ents[ent];
    unsigned s = l->state[ent] & E_ENTS_ABSENT;
    int32_t value = 0;
    int k;
    if (t->flags & E_ENT_START_DISABLED) s |= E_ENTS_DISABLED;
    switch (t->cls) {
    case E_CLASS_LOGIC_TIMER:
        if (e_logic_key(e, ent, E_KEY_TIMER_START_ON)) s |= E_ENTS_ON;
        value = e_logic_key(e, ent, E_KEY_TIMER_SECONDS);
        break;
    case E_CLASS_MATH_COUNTER:
        value = e_logic_key(e, ent, E_KEY_COUNTER_INITIAL);
        break;
    case E_CLASS_LOGIC_BRANCH:
        if (e_logic_key(e, ent, E_KEY_BRANCH_INITIAL)) s |= E_ENTS_ON;
        break;
    case E_CLASS_FUNC_DOOR:
    case E_CLASS_FUNC_DOOR_ROTATING:
        if (e_logic_key(e, ent, t->cls == E_CLASS_FUNC_DOOR ? (int)E_KEY_DOOR_OPEN
                                                            : (int)E_KEY_ROTATING_OPEN)) {
            s |= E_ENTS_ON | E_ENTS_NOT_SOLID;
            value = E_FX_ONE;
        }
        break;
    case E_CLASS_PROP_DYNAMIC:
        if (e_logic_key(e, ent, E_KEY_PROP_HIDDEN)) s |= E_ENTS_HIDDEN;
        if (!e_logic_key(e, ent, E_KEY_PROP_SOLID)) s |= E_ENTS_NOT_SOLID;
        break;
    default:
        break;
    }
    l->state[ent] = (uint8_t)s;
    if (t->slot != E_LOGIC_NONE) l->values[t->slot] = value;
    for (k = 0; k < t->noutputs; k++) {
        const e_ent_output *o = &l->data->outputs[t->first_output + k];
        if (o->once != E_LOGIC_NONE) e_logic__set_bit(l->once, o->once, 0);
    }
}

/* ------------------------------------------------------------------------- */
/* Messages                                                                  */
/* ------------------------------------------------------------------------- */

void e_logic__push(e_logic *l, int kind, unsigned target, unsigned input, int32_t param,
                   e_fx delay, unsigned activator, unsigned caller)
{
    e_logic_item *it;
    if (l->nqueue >= E_LOGIC_QUEUE) {
        l->dropped++;
        E_FAIL("the queue of messages is full (E_LOGIC_QUEUE)");
        return;
    }
    it = &l->queue[l->nqueue++];
    it->due = delay;
    it->param = param;
    it->seq = l->seq++;
    it->target = (uint16_t)target;
    it->activator = (uint16_t)activator;
    it->caller = (uint16_t)caller;
    it->input = (uint8_t)input;
    it->kind = (uint8_t)kind;
}

static void logic_drop(e_logic *l, int i)
{
    l->queue[i] = l->queue[--l->nqueue];
}

void e_logic_fire(e_engine *e, int ent, int output, int32_t value, int activator)
{
    e_logic *l = e_logic__get(e);
    const e_ent *t;
    unsigned act;
    int k;
    if (!logic_valid(l, ent) || (l->state[ent] & LOGIC_GONE)) return;
    t = &l->data->ents[ent];
    act = logic_valid(l, activator) ? (unsigned)activator : E_LOGIC_NONE;
    for (k = 0; k < t->noutputs; k++) {
        const e_ent_output *o = &l->data->outputs[t->first_output + k];
        unsigned to = o->target;
        if (o->output != output) continue;
        if (o->to == E_TO_MACHINE) {
            if (e_gs__running(l, to)) {
                e_logic__push(l, E_ITEM_LISTEN, to, o->input, value, o->delay, act,
                              (unsigned)ent);
            }
            continue;
        }
        if (o->once != E_LOGIC_NONE) {
            if (e_logic__bit(l->once, o->once)) continue;
            e_logic__set_bit(l->once, o->once, 1);
        }
        if (o->to == E_TO_ACTIVATOR) to = act;
        else if (o->to == E_TO_CALLER) to = (unsigned)ent;
        if (to == E_LOGIC_NONE) continue;
        e_logic__push(l, E_ITEM_INPUT, to, o->input,
                      (o->flags & E_OUTPUT_HAS_PARAM) ? o->param : value, o->delay, act,
                      (unsigned)ent);
    }
}

void e_logic_send(e_engine *e, int ent, int input, int32_t param, e_fx delay)
{
    e_logic *l = e_logic__get(e);
    if (!logic_valid(l, ent)) return;
    e_logic__push(l, E_ITEM_INPUT, (unsigned)ent, (unsigned)input, param, delay, E_LOGIC_NONE,
                  E_LOGIC_NONE);
}

uint32_t e_logic_dropped(e_engine *e)
{
    const e_logic *l = e_logic__get(e);
    return l != NULL ? l->dropped : 0u;
}

/* ------------------------------------------------------------------------- */
/* Loadgroups                                                                */
/* ------------------------------------------------------------------------- */

int e_logic_group_loaded(e_engine *e, int group)
{
    const e_logic *l = e_logic__get(e);
    return l != NULL && group >= 0 && group < l->data->ngroups &&
           e_logic__bit(l->groups, (unsigned)group);
}

void e_logic_load_group(e_engine *e, int group)
{
    e_logic *l = e_logic__get(e);
    const e_loadgroup *g;
    int i;
    if (l == NULL || group < 0 || group >= l->data->ngroups ||
        e_logic__bit(l->groups, (unsigned)group)) {
        return;
    }
    e_logic__set_bit(l->groups, (unsigned)group, 1);
    g = &l->data->groups[group];
    for (i = g->first_ent; i < g->first_ent + g->nents; i++) {
        l->state[i] = 0;
        logic_reset_ent(e, l, i);
    }
    /* All present before the first of them reacts. */
    for (i = g->first_ent; i < g->first_ent + g->nents; i++) {
        if (logic_here(e, l, i)) (void)e_logic__event(e, i, E_ENT_EV_ENTER, 0);
    }
}

/* Forgets that the player is inside entity `ent`. */
static void logic_untouch(e_logic *l, int ent)
{
    int k;
    for (k = 0; k < l->ntouched; k++) {
        if (l->touched[k] == ent) {
            l->touched[k] = l->touched[--l->ntouched];
            break;
        }
    }
    l->state[ent] = (uint8_t)(l->state[ent] & ~E_ENTS_TOUCHED);
}

void e_logic_unload_group(e_engine *e, int group)
{
    e_logic *l = e_logic__get(e);
    const e_loadgroup *g;
    int i, first, end;
    if (!e_logic_group_loaded(e, group)) return;
    g = &l->data->groups[group];
    first = g->first_ent;
    end = first + g->nents;
    for (i = first; i < end; i++) {
        if (logic_here(e, l, i)) (void)e_logic__event(e, i, E_ENT_EV_LEAVE, 0);
        logic_untouch(l, i);
        l->state[i] |= E_ENTS_ABSENT;
    }
    for (i = l->nqueue - 1; i >= 0; i--) {
        const e_logic_item *it = &l->queue[i];
        if ((it->kind == E_ITEM_INPUT && it->target >= first && it->target < end) ||
            (it->caller >= first && it->caller < end)) {
            logic_drop(l, i);
        }
    }
    e_logic__set_bit(l->groups, (unsigned)group, 0);
}

/* ------------------------------------------------------------------------- */
/* Classes of the core                                                       */
/* ------------------------------------------------------------------------- */

/* A counter's new value, with its limits. */
static void logic_counter(e_engine *e, int ent, int64_t v, int activator)
{
    int32_t *value = e_logic_value(e, ent);
    int32_t lo = e_logic_key(e, ent, E_KEY_COUNTER_MIN);
    int32_t hi = e_logic_key(e, ent, E_KEY_COUNTER_MAX);
    int limited = lo != 0 || hi != 0;   /* both 0: no limit */
    int32_t before = *value;
    if (!limited) {
        lo = INT32_MIN;
        hi = INT32_MAX;
    }
    *value = v < lo ? lo : v > hi ? hi : (int32_t)v;
    e_logic_fire(e, ent, E_OUT_OUT_VALUE, *value, activator);
    if (limited && *value != before) {
        if (*value == hi) e_logic_fire(e, ent, E_OUT_ON_HIT_MAX, *value, activator);
        if (*value == lo) e_logic_fire(e, ent, E_OUT_ON_HIT_MIN, *value, activator);
    }
}

static void logic_press(e_engine *e, int ent, int activator)
{
    if (!e_logic_live(e, ent) || (e_logic_state(e, ent) & E_ENTS_SPENT)) return;
    if (e_logic_key(e, ent, E_KEY_BUTTON_ONCE)) e_logic_set_state(e, ent, 0, E_ENTS_SPENT);
    e_logic_fire(e, ent, E_OUT_ON_PRESSED, 0, activator);
}

static void logic_kill(e_engine *e, int ent)
{
    e_logic *l = e_logic__get(e);
    if (ent == 0) return;   /* the player is always there */
    if (logic_here(e, l, ent)) (void)e_logic__event(e, ent, E_ENT_EV_LEAVE, 0);
    logic_untouch(l, ent);
    l->state[ent] |= E_ENTS_KILLED;
}

/* An input of a core class; 0 when it is not one. */
static int logic_class_input(e_engine *e, int ent, const e_ent_msg *m)
{
    const e_logic *l = e_logic__get(e);
    int enabled = !(l->state[ent] & E_ENTS_DISABLED);
    int32_t *value = e_logic_value(e, ent);
    switch (l->data->ents[ent].cls) {
    case E_CLASS_LOGIC_RELAY:
        if (m->input != E_IN_TRIGGER) return 0;
        if (enabled) e_logic_fire(e, ent, E_OUT_ON_TRIGGER, m->param, m->activator);
        return 1;
    case E_CLASS_LOGIC_TIMER:
        if (m->input == E_IN_START) {
            *value = m->param > 0 ? m->param : e_logic_key(e, ent, E_KEY_TIMER_SECONDS);
            e_logic_set_state(e, ent, 0, E_ENTS_ON);
        } else if (m->input == E_IN_STOP) {
            e_logic_set_state(e, ent, E_ENTS_ON, 0);
        } else {
            return 0;
        }
        return 1;
    case E_CLASS_MATH_COUNTER:
        if (!enabled) return 1;
        if (m->input == E_IN_ADD) {
            logic_counter(e, ent, (int64_t)*value + m->param, m->activator);
        } else if (m->input == E_IN_SUBTRACT) {
            logic_counter(e, ent, (int64_t)*value - m->param, m->activator);
        } else if (m->input == E_IN_SET_VALUE) {
            logic_counter(e, ent, m->param, m->activator);
        } else {
            return 0;
        }
        return 1;
    case E_CLASS_LOGIC_BRANCH:
        if (m->input == E_IN_SET_VALUE) {
            e_logic_set_state(e, ent, E_ENTS_ON, m->param != 0 ? E_ENTS_ON : 0u);
        } else if (m->input == E_IN_TEST) {
            int on = (l->state[ent] & E_ENTS_ON) != 0;
            if (enabled) e_logic_fire(e, ent, on ? E_OUT_ON_TRUE : E_OUT_ON_FALSE, 0,
                                      m->activator);
        } else {
            return 0;
        }
        return 1;
    case E_CLASS_LOGIC_LOADGROUP: {
        int group = (int)e_logic_key(e, ent, E_KEY_LOADGROUP_GROUP);
        if (!enabled) return 1;
        if (m->input == E_IN_LOAD) {
            e_logic_load_group(e, group);
            e_logic_fire(e, ent, E_OUT_ON_LOADED, 0, m->activator);
        } else if (m->input == E_IN_UNLOAD) {
            e_logic_unload_group(e, group);
            e_logic_fire(e, ent, E_OUT_ON_UNLOADED, 0, m->activator);
        } else {
            return 0;
        }
        return 1;
    }
    case E_CLASS_FUNC_BUTTON:
        if (m->input != E_IN_PRESS) return 0;
        logic_press(e, ent, m->activator);
        return 1;
    case E_CLASS_PROP_DYNAMIC:
        if (m->input == E_IN_SHOW) {
            e_logic_set_state(e, ent, E_ENTS_HIDDEN, 0);
        } else if (m->input == E_IN_HIDE) {
            e_logic_set_state(e, ent, 0, E_ENTS_HIDDEN);
        } else if (m->input == E_IN_ENABLE_COLLISION) {
            e_logic_set_state(e, ent, E_ENTS_NOT_SOLID, 0);
        } else if (m->input == E_IN_DISABLE_COLLISION) {
            e_logic_set_state(e, ent, 0, E_ENTS_NOT_SOLID);
        } else {
            return 0;
        }
        return 1;
    default:
        return 0;
    }
}

static void logic_input(e_engine *e, int ent, const e_ent_msg *m)
{
    e_logic *l = e_logic__get(e);
    int k;
    if (!logic_valid(l, ent) || (l->state[ent] & LOGIC_GONE)) return;
    k = l->data->ents[ent].cls;
    /* A door toggles itself, not whether it listens. */
    switch (m->input == E_IN_TOGGLE &&
                    (k == E_CLASS_FUNC_DOOR || k == E_CLASS_FUNC_DOOR_ROTATING)
                ? (int)E_IN_OPEN
                : m->input) {
    case E_IN_ENABLE:  l->state[ent] = (uint8_t)(l->state[ent] & ~E_ENTS_DISABLED); return;
    case E_IN_DISABLE: l->state[ent] |= E_ENTS_DISABLED; return;
    case E_IN_TOGGLE:  l->state[ent] ^= E_ENTS_DISABLED; return;
    case E_IN_KILL:    logic_kill(e, ent); return;
    case E_IN_FIRE_USER1:
    case E_IN_FIRE_USER2:
    case E_IN_FIRE_USER3:
    case E_IN_FIRE_USER4:
        e_logic_fire(e, ent, E_OUT_ON_USER1 + (m->input - E_IN_FIRE_USER1), m->param,
                     m->activator);
        return;
    default:
        break;
    }
    if (logic_class_input(e, ent, m)) return;
    for (k = 0; k < l->cfg->nsets; k++) {
        const e_class_set *s = l->cfg->sets[k];
        if (s->input != NULL && s->input(e, ent, m)) return;
    }
}

/* An event of a core class; 0 when it has no answer to it. */
static int logic_class_event(e_engine *e, int ent, int event, int32_t arg)
{
    int cls = e_logic__get(e)->data->ents[ent].cls;
    int32_t *value = e_logic_value(e, ent);
    switch (cls) {
    case E_CLASS_LOGIC_AUTO:
        if (event == E_ENT_EV_ENTER && e_logic_live(e, ent)) {
            e_logic_fire(e, ent, E_OUT_ON_MAP_SPAWN, 0, 0);
        }
        return 1;
    case E_CLASS_TRIGGER_MULTIPLE:
        if (event == E_ENT_EV_TOUCH) {
            *value = e_logic_key(e, ent, E_KEY_TRIGGER_WAIT);
            e_logic_fire(e, ent, E_OUT_ON_TRIGGER, 0, 0);
        } else if (event == E_ENT_EV_INSIDE && e_logic_key(e, ent, E_KEY_TRIGGER_WAIT) > 0) {
            *value -= arg;
            if (*value <= 0) {
                *value = e_logic_key(e, ent, E_KEY_TRIGGER_WAIT);
                e_logic_fire(e, ent, E_OUT_ON_TRIGGER, 0, 0);
            }
        }
        return 1;
    case E_CLASS_TRIGGER_ONCE:
        if (event == E_ENT_EV_TOUCH) {
            e_logic_fire(e, ent, E_OUT_ON_TRIGGER, 0, 0);
            logic_kill(e, ent);
        }
        return 1;
    case E_CLASS_FUNC_BUTTON:
        if (event == E_ENT_EV_USE) {
            if (e_logic_state(e, ent) & E_ENTS_SPENT) return 0;
            logic_press(e, ent, 0);
            return 1;
        }
        return 0;
    default:
        return 0;
    }
}

int e_logic__event(e_engine *e, int ent, int event, int32_t arg)
{
    const e_logic *l = e_logic__get(e);
    int k;
    if (event == E_ENT_EV_TOUCH) e_logic_fire(e, ent, E_OUT_ON_START_TOUCH, 0, 0);
    if (event == E_ENT_EV_UNTOUCH) e_logic_fire(e, ent, E_OUT_ON_END_TOUCH, 0, 0);
    if (logic_class_event(e, ent, event, arg)) return 1;
    for (k = 0; k < l->cfg->nsets; k++) {
        const e_class_set *s = l->cfg->sets[k];
        if (s->event != NULL && s->event(e, ent, event, arg)) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Zones                                                                     */
/* ------------------------------------------------------------------------- */

void e_logic_set_activator(e_engine *e, int in_vehicle, int vehicle_ent)
{
    e_logic *l = e_logic__get(e);
    if (l == NULL) return;
    l->act_in_vehicle = (uint8_t)(in_vehicle != 0);
    l->act_vehicle = (int16_t)(in_vehicle && vehicle_ent >= 0 ? vehicle_ent : -1);
}

/* Whether the filter of a trigger (keys `activator`, `vehicle`) lets the player
 * in as it is now; the other classes take it any way. */
static int logic_lets_in(e_engine *e, const e_logic *l, int ent)
{
    int cls = l->data->ents[ent].cls;
    int32_t who, vehicle;
    if (cls != E_CLASS_TRIGGER_MULTIPLE && cls != E_CLASS_TRIGGER_ONCE) return 1;
    who = e_logic_key(e, ent, E_KEY_TRIGGER_ACTIVATOR);
    vehicle = e_logic_key(e, ent, E_KEY_TRIGGER_VEHICLE);
    if (vehicle >= 0) return l->act_in_vehicle && l->act_vehicle == vehicle;
    if (who == E_ACTIVATOR_ON_FOOT) return !l->act_in_vehicle;
    if (who == E_ACTIVATOR_IN_VEHICLE) return l->act_in_vehicle;
    return 1;
}

/* The live entities whose zones contain p and let the player in: at most
 * E_LOGIC_TOUCHED of them. */
static int logic_zones(e_engine *e, e_vec3 p, uint16_t *out)
{
    const e_logic *l = e_logic__get(e);
    /* Room for zones of scenery and for entities with several zones. */
    e_world_zone z[2 * E_LOGIC_TOUCHED];
    int n = e_world_zones_at(e_engine_world(e), p, z, 2 * E_LOGIC_TOUCHED);
    int k, j, m = 0;
    for (k = 0; k < n && k < 2 * E_LOGIC_TOUCHED && m < E_LOGIC_TOUCHED; k++) {
        int ent = (int)z[k].volume->entity - 1;
        if (ent < 0 || !e_logic_live(e, ent) || !logic_lets_in(e, l, ent)) continue;
        for (j = 0; j < m && out[j] != ent; j++) {}
        if (j == m) out[m++] = (uint16_t)ent;
    }
    return m;
}

static void logic_touch(e_engine *e, e_fx dt, e_vec3 p)
{
    e_logic *l = e_logic__get(e);
    uint16_t now[E_LOGIC_TOUCHED], before[E_LOGIC_TOUCHED];
    int n = logic_zones(e, p, now), nb = l->ntouched, k, j;
    int settle = l->settle;

    l->settle = 0;
    memcpy(before, l->touched, sizeof(before));
    memcpy(l->touched, now, sizeof(now));
    l->ntouched = (uint8_t)n;
    for (k = 0; k < nb; k++) {
        for (j = 0; j < n && now[j] != before[k]; j++) {}
        if (j < n) continue;
        l->state[before[k]] = (uint8_t)(l->state[before[k]] & ~E_ENTS_TOUCHED);
        if (e_logic_live(e, before[k])) (void)e_logic__event(e, before[k], E_ENT_EV_UNTOUCH, 0);
    }
    for (k = 0; k < n; k++) {
        int in = now[k];
        int was = (l->state[in] & E_ENTS_TOUCHED) != 0;
        if (!e_logic_live(e, in)) continue;   /* killed by one before it */
        l->state[in] |= E_ENTS_TOUCHED;
        if (!was && !settle) (void)e_logic__event(e, in, E_ENT_EV_TOUCH, 0);
        if (e_logic_live(e, in)) (void)e_logic__event(e, in, E_ENT_EV_INSIDE, dt);
    }
}

int e_logic_use(e_engine *e, e_vec3 pos)
{
    uint16_t in[E_LOGIC_TOUCHED];
    int n, k;
    if (e_logic__get(e) == NULL) return 0;
    n = logic_zones(e, pos, in);
    for (k = 0; k < n; k++) {
        if (e_logic__event(e, in[k], E_ENT_EV_USE, 0)) return 1;
    }
    return 0;
}

static void logic_forget_zones(e_logic *l)
{
    int k;
    for (k = 0; k < l->ntouched; k++) {
        l->state[l->touched[k]] = (uint8_t)(l->state[l->touched[k]] & ~E_ENTS_TOUCHED);
    }
    l->ntouched = 0;
    l->settle = 1;
}

void e_logic_teleported(e_engine *e)
{
    e_logic *l = e_logic__get(e);
    if (l != NULL) logic_forget_zones(l);
}

/* ------------------------------------------------------------------------- */
/* Lifecycle and frame                                                       */
/* ------------------------------------------------------------------------- */

int e_logic_init(e_engine *e, const e_logic_config *cfg)
{
    const e_logic_data *d = e_engine_world(e)->data->logic;
    e_logic *l;
    int k;
    if (d == NULL) return 0;
    E_ASSERT(d->nents >= 1 && d->nents <= E_MAX_ENTS && d->nslots <= E_MAX_ENT_VALUES &&
             d->nonce <= E_MAX_ONCE && d->nvars <= E_MAX_GS_VARS &&
             d->nflags <= E_MAX_GS_FLAGS && d->nresults <= E_MAX_GS_RESULTS &&
             d->ngroups <= E_MAX_GROUPS && d->nroots <= E_MAX_GS_STACKS);
    l = E_ARENA_NEW(e_mem_persistent(), e_logic, 1);
    if (l == NULL) return 0;
    memset(l, 0, sizeof(*l));
    l->cfg = cfg;
    l->data = d;
    l->act_vehicle = -1;
    *e_engine_logic(e) = l;
    e_engine_world(e)->ents = l->state;
    for (k = 0; k < cfg->nsets; k++) {
        if (cfg->sets[k]->init != NULL) cfg->sets[k]->init(e);
    }
    return 1;
}

static void logic_enter_scene(e_engine *e, e_logic *l)
{
    const unsigned scene = e_engine_world(e)->data->scene;
    int i;
    logic_forget_zones(l);
    for (i = 0; i < l->data->nents; i++) {
        const e_ent *t = &l->data->ents[i];
        if (t->scene == scene && (t->flags & E_ENT_RESET)) logic_reset_ent(e, l, i);
    }
    for (i = 0; i < l->data->nents; i++) {
        if (l->data->ents[i].scene == scene && logic_here(e, l, i)) {
            (void)e_logic__event(e, i, E_ENT_EV_ENTER, 0);
        }
    }
}

void e_logic_scene_entered(e_engine *e)
{
    e_logic *l = e_logic__get(e);
    if (l != NULL) logic_enter_scene(e, l);
}

void e_logic_start(e_engine *e)
{
    e_logic *l = e_logic__get(e);
    int i;
    if (l == NULL) return;
    l->nqueue = 0;
    l->ntouched = 0;
    l->dropped = 0;
    memset(l->groups, 0, sizeof(l->groups));
    memset(l->flags, 0, sizeof(l->flags));
    memset(l->results, 0, sizeof(l->results));
    memset(l->once, 0, sizeof(l->once));
    memset(l->state, 0, sizeof(l->state));
    memset(l->stacks, 0, sizeof(l->stacks));
    for (i = 0; i < l->data->nents; i++) {
        unsigned g = l->data->ents[i].group;
        if (g != E_LOGIC_NONE) {
            if (l->data->groups[g].start_loaded) {
                e_logic__set_bit(l->groups, g, 1);
            } else {
                l->state[i] = E_ENTS_ABSENT;
            }
        }
        logic_reset_ent(e, l, i);
    }
    logic_enter_scene(e, l);
    e_gs__start(e);
}

/* The timers of every scene: a deadline goes on while the player is indoors. */
static void logic_timers(e_engine *e, e_logic *l, e_fx dt)
{
    int s;
    for (s = 0; s < l->data->nslots; s++) {
        int ent = l->data->slots[s];
        if (l->data->ents[ent].cls != E_CLASS_LOGIC_TIMER || !(l->state[ent] & E_ENTS_ON) ||
            (l->state[ent] & (LOGIC_GONE | E_ENTS_DISABLED))) {
            continue;
        }
        l->values[s] -= dt;
        if (l->values[s] > 0) continue;
        if (e_logic_key(e, ent, E_KEY_TIMER_REPEAT)) {
            /* At most one shot per frame: a long frame does not pile them up. */
            l->values[s] += e_logic_key(e, ent, E_KEY_TIMER_SECONDS);
            if (l->values[s] < 0) l->values[s] = 0;
        } else {
            l->state[ent] = (uint8_t)(l->state[ent] & ~E_ENTS_ON);
        }
        e_logic_fire(e, ent, E_OUT_ON_TIMER, 0, -1);
    }
}

/* Delivers what is due, the oldest first, until nothing is or the cap. */
static void logic_deliver(e_engine *e, e_logic *l)
{
    int n;
    for (n = 0; n < E_LOGIC_PER_FRAME; n++) {
        e_logic_item it;
        int i, best = -1;
        for (i = 0; i < l->nqueue; i++) {
            const e_logic_item *q = &l->queue[i];
            if (q->due > 0) continue;
            if (best < 0 || q->due < l->queue[best].due ||
                (q->due == l->queue[best].due &&
                 (int32_t)(q->seq - l->queue[best].seq) < 0)) {
                best = i;
            }
        }
        if (best < 0) return;
        it = l->queue[best];
        logic_drop(l, best);
        if (it.kind == E_ITEM_INPUT) {
            e_ent_msg m;
            m.param = it.param;
            m.input = it.input;
            m.activator = it.activator == E_LOGIC_NONE ? -1 : (int)it.activator;
            m.caller = it.caller >= E_LOGIC_OF_MACHINE ? -1 : (int)it.caller;
            logic_input(e, it.target, &m);
        } else {
            e_gs__deliver(e, &it);
        }
    }
}

void e_logic_update(e_engine *e, e_fx dt, const e_vec3 *player)
{
    e_logic *l = e_logic__get(e);
    int i;
    if (l == NULL) return;
    if (dt > 0) {
        if (player != NULL) logic_touch(e, dt, *player);
        logic_timers(e, l, dt);
        for (i = 0; i < l->cfg->nsets; i++) {
            if (l->cfg->sets[i]->update != NULL) l->cfg->sets[i]->update(e, dt);
        }
        for (i = 0; i < l->nqueue; i++) {
            /* What was just sent without delay goes after what was waiting. */
            if (l->queue[i].due > 0) l->queue[i].due -= dt;
        }
        e_gs__tick(e, dt);
    }
    logic_deliver(e, l);
}

/* ------------------------------------------------------------------------- */
/* Flags and results                                                         */
/* ------------------------------------------------------------------------- */

int e_logic_flag(e_engine *e, int flag)
{
    const e_logic *l = e_logic__get(e);
    return l != NULL && flag >= 0 && flag < l->data->nflags &&
           e_logic__bit(l->flags, (unsigned)flag);
}

void e_logic_set_flag(e_engine *e, int flag, int value)
{
    e_logic *l = e_logic__get(e);
    if (l != NULL && flag >= 0 && flag < l->data->nflags) {
        e_logic__set_bit(l->flags, (unsigned)flag, value);
    }
}

int e_logic_result(e_engine *e, int result)
{
    const e_logic *l = e_logic__get(e);
    return l != NULL && result >= 0 && result < l->data->nresults &&
           e_logic__bit(l->results, (unsigned)result);
}

int32_t e_logic_var(e_engine *e, int var)
{
    const e_logic *l = e_logic__get(e);
    return l != NULL && var >= 0 && var < l->data->nvars ? l->vars[var] : 0;
}
