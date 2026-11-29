/*
 * e_gamestate.c - the gamestates: stacks of state machines (e_logic.h).
 *
 * Only the machine on top of a stack reacts; the ones under it wait for its
 * result. What a machine or a state loads is unloaded when it ends, and the
 * messages it sent with a delay are cancelled.
 */
#include "e_logic_internal.h"

static e_gs_frame *gs_top(e_gs_stack *s)
{
    return s->depth > 0 ? &s->frames[s->depth - 1] : NULL;
}

int e_gs__running(const e_logic *l, unsigned machine)
{
    int s, k;
    for (s = 0; s < E_MAX_GS_STACKS; s++) {
        for (k = 0; k < l->stacks[s].depth; k++) {
            if (l->stacks[s].frames[k].machine == machine) return 1;
        }
    }
    return 0;
}

static void gs_tell(e_engine *e, int event, int stack, int machine, int arg)
{
    const e_logic *l = e_logic__get(e);
    if (l->cfg->on_state != NULL) l->cfg->on_state(e, event, stack, machine, arg);
}

/* Cancels what `machine` sent for later; with `all`, also what it was going to
 * be told. */
static void gs_cancel(e_logic *l, unsigned machine, int all)
{
    int i, n = 0;
    for (i = 0; i < l->nqueue; i++) {
        const e_logic_item *it = &l->queue[i];
        int sent = it->due > 0 && it->caller == (E_LOGIC_OF_MACHINE | machine);
        int told = all && it->kind != E_ITEM_INPUT && it->target == machine;
        if (!sent && !told) l->queue[n++] = *it;
    }
    l->nqueue = (uint16_t)n;
}

static int gs_in(const e_logic_data *d, unsigned group, unsigned first, unsigned n)
{
    unsigned k;
    for (k = 0; k < n; k++) {
        if (d->lists[first + k] == group) return 1;
    }
    return 0;
}

static void gs_unload(e_engine *e, const e_logic_data *d, unsigned first, unsigned n)
{
    unsigned k;
    for (k = 0; k < n; k++) e_logic_unload_group(e, d->lists[first + k]);
}

static void gs_load(e_engine *e, const e_logic_data *d, unsigned first, unsigned n)
{
    unsigned k;
    for (k = 0; k < n; k++) e_logic_load_group(e, d->lists[first + k]);
}

/* ------------------------------------------------------------------------- */
/* Conditions                                                                */
/* ------------------------------------------------------------------------- */

static int gs_holds(e_engine *e, const e_logic *l, const e_gs_cond *c)
{
    int32_t v;
    switch (c->op) {
    case E_GS_IF_FLAG:   v = e_logic__bit(l->flags, c->index); break;
    case E_GS_IF_VAR:    v = l->vars[c->index]; break;
    case E_GS_IF_RESULT: v = e_logic__bit(l->results, c->index); break;
    default:             v = e_engine_world(e)->data->scene; break;
    }
    switch (c->cmp) {
    case E_GS_EQ: return v == c->value;
    case E_GS_NE: return v != c->value;
    case E_GS_LT: return v < c->value;
    case E_GS_LE: return v <= c->value;
    case E_GS_GT: return v > c->value;
    default:      return v >= c->value;
    }
}

static int gs_conds(e_engine *e, const e_gs_rule *r)
{
    const e_logic *l = e_logic__get(e);
    int k;
    for (k = 0; k < r->nconds; k++) {
        if (!gs_holds(e, l, &l->data->conds[r->first_cond + k])) return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* States                                                                    */
/* ------------------------------------------------------------------------- */

static void gs_do(e_engine *e, int stack, unsigned first, unsigned n, int activator);
static void gs_rules(e_engine *e, int stack, int kind, unsigned arg, e_fx t0, e_fx t1,
                     int activator);
static void gs_push(e_engine *e, int stack, unsigned machine);

/* Enters state `state` of the top machine: its groups are loaded, except the
 * ones already there. */
static void gs_enter(e_engine *e, int stack, unsigned state)
{
    e_logic *l = e_logic__get(e);
    e_gs_stack *s = &l->stacks[stack];
    e_gs_frame *f = gs_top(s);
    const e_gs_state *st = &l->data->states[state];
    uint16_t serial;

    f->state = (uint16_t)state;
    f->time = 0;
    serial = ++s->serial;
    gs_load(e, l->data, st->first_group, st->ngroups);
    gs_tell(e, E_GS_EV_ENTER, stack, f->machine, (int)state);
    gs_do(e, stack, st->first_enter, st->nenter, -1);
    /* An enter action may have gone elsewhere already. */
    if (s->serial == serial && st->run != E_LOGIC_NONE) gs_push(e, stack, st->run);
}

static void gs_goto(e_engine *e, int stack, unsigned state)
{
    e_logic *l = e_logic__get(e);
    e_gs_stack *s = &l->stacks[stack];
    e_gs_frame *f = gs_top(s);
    const e_gs_state *from = &l->data->states[f->state], *to = &l->data->states[state];
    unsigned k;

    s->serial++;
    gs_do(e, stack, from->first_exit, from->nexit, -1);
    gs_cancel(l, f->machine, 0);
    for (k = 0; k < from->ngroups; k++) {
        unsigned g = l->data->lists[from->first_group + k];
        if (!gs_in(l->data, g, to->first_group, to->ngroups)) e_logic_unload_group(e, (int)g);
    }
    gs_enter(e, stack, state);
}

static void gs_init_vars(e_logic *l, const e_gs_machine *m)
{
    int k;
    for (k = 0; k < m->nvars; k++) l->vars[m->first_var + k] = l->data->vars[m->first_var + k];
}

/* Runs `machine` on top of the stack. */
static void gs_push(e_engine *e, int stack, unsigned machine)
{
    e_logic *l = e_logic__get(e);
    e_gs_stack *s = &l->stacks[stack];
    const e_gs_machine *m = &l->data->machines[machine];
    e_gs_frame *f;

    /* The compiler checks the depth and that no machine runs twice. */
    E_ASSERT(s->depth < E_MAX_GS_DEPTH);
    if (s->depth >= E_MAX_GS_DEPTH) return;
    f = &s->frames[s->depth++];
    f->machine = (uint16_t)machine;
    f->snap = E_LOGIC_NONE;
    gs_init_vars(l, m);
    gs_load(e, l->data, m->first_group, m->ngroups);
    gs_enter(e, stack, m->start);
}

static void gs_finish(e_engine *e, int stack, unsigned result)
{
    e_logic *l = e_logic__get(e);
    e_gs_stack *s = &l->stacks[stack];
    unsigned machine = gs_top(s)->machine;
    const e_gs_machine *m = &l->data->machines[machine];
    const e_gs_state *st = &l->data->states[gs_top(s)->state];

    s->serial++;
    gs_do(e, stack, st->first_exit, st->nexit, -1);
    gs_unload(e, l->data, st->first_group, st->ngroups);
    gs_unload(e, l->data, m->first_group, m->ngroups);
    gs_cancel(l, machine, 1);
    s->depth--;
    s->serial++;
    e_logic__set_bit(l->results, result, 1);
    gs_tell(e, E_GS_EV_FINISH, stack, (int)machine, (int)result);
    if (s->depth > 0) gs_rules(e, stack, E_GS_ON_RESULT, result, 0, 0, -1);
}

/* Back to the snapshot of the top machine, or to its start. */
static void gs_restore(e_engine *e, int stack)
{
    e_logic *l = e_logic__get(e);
    e_gs_stack *s = &l->stacks[stack];
    e_gs_frame *f = gs_top(s);
    const e_gs_machine *m = &l->data->machines[f->machine];
    const e_gs_state *st = &l->data->states[f->state];
    int had = f->snap != E_LOGIC_NONE, k;

    s->serial++;
    gs_unload(e, l->data, st->first_group, st->ngroups);
    gs_unload(e, l->data, m->first_group, m->ngroups);
    gs_cancel(l, f->machine, 1);
    gs_init_vars(l, m);
    for (k = 0; had && k < m->nvars; k++) {
        l->vars[m->first_var + k] = l->snap_vars[m->first_var + k];
    }
    gs_tell(e, E_GS_EV_RESTORE, stack, f->machine, had);
    gs_load(e, l->data, m->first_group, m->ngroups);
    gs_enter(e, stack, had ? f->snap : m->start);
}

/* ------------------------------------------------------------------------- */
/* Actions and rules                                                         */
/* ------------------------------------------------------------------------- */

/* Runs actions of the top machine. GOTO, FINISH and RESTORE come last (the
 * compiler checks it). */
static void gs_do(e_engine *e, int stack, unsigned first, unsigned n, int activator)
{
    e_logic *l = e_logic__get(e);
    e_gs_frame *f = gs_top(&l->stacks[stack]);
    const unsigned machine = f->machine;
    int snapped = 0;
    unsigned k;

    for (k = 0; k < n; k++) {
        const e_gs_action *a = &l->data->actions[first + k];
        switch (a->op) {
        case E_GS_SEND: {
            unsigned to = a->target;
            if (a->to == E_TO_ACTIVATOR) to = activator < 0 ? E_LOGIC_NONE : (unsigned)activator;
            if (to != E_LOGIC_NONE) {
                e_logic__push(l, E_ITEM_INPUT, to, a->input, a->value, a->delay,
                              activator < 0 ? E_LOGIC_NONE : (unsigned)activator,
                              E_LOGIC_OF_MACHINE | machine);
            }
            break;
        }
        case E_GS_SET:
            l->vars[a->target] = a->value;
            e_logic__push(l, E_ITEM_VAR, machine, a->target, 0, 0, E_LOGIC_NONE, E_LOGIC_NONE);
            break;
        case E_GS_ADD:
            l->vars[a->target] = (int32_t)((uint32_t)l->vars[a->target] + (uint32_t)a->value);
            e_logic__push(l, E_ITEM_VAR, machine, a->target, 0, 0, E_LOGIC_NONE, E_LOGIC_NONE);
            break;
        case E_GS_SET_FLAG:   e_logic__set_bit(l->flags, a->target, 1); break;
        case E_GS_CLEAR_FLAG: e_logic__set_bit(l->flags, a->target, 0); break;
        case E_GS_SNAPSHOT: {
            const e_gs_machine *m = &l->data->machines[machine];
            int v;
            for (v = 0; v < m->nvars; v++) l->snap_vars[m->first_var + v] = l->vars[m->first_var + v];
            f->snap = f->state;
            snapped = 1;
            gs_tell(e, E_GS_EV_SNAPSHOT, stack, (int)machine, f->state);
            break;
        }
        case E_GS_GOTO:
            /* A snapshot taken on the way in comes back to the state entered. */
            if (snapped) f->snap = a->target;
            gs_goto(e, stack, a->target);
            return;
        case E_GS_FINISH:
            gs_finish(e, stack, a->target);
            return;
        default:
            gs_restore(e, stack);
            return;
        }
    }
}

/* The rules of one list that answer to (kind, arg): every one whose conditions
 * hold, until one changes the state. Returns 1 when one did. */
static int gs_rule_list(e_engine *e, int stack, unsigned first, unsigned n, int kind,
                        unsigned arg, e_fx t0, e_fx t1, int activator)
{
    e_logic *l = e_logic__get(e);
    e_gs_stack *s = &l->stacks[stack];
    const uint16_t serial = s->serial;
    unsigned k;
    for (k = 0; k < n; k++) {
        const e_gs_rule *r = &l->data->rules[first + k];
        if (r->kind != kind) continue;
        if (kind == E_GS_AFTER) {
            if (!(r->time > t0 && r->time <= t1)) continue;
        } else if (r->arg != arg && !(kind == E_GS_ON_RESULT && r->arg == E_LOGIC_NONE)) {
            continue;
        }
        if (!gs_conds(e, r)) continue;
        gs_do(e, stack, r->first_action, r->nactions, activator);
        if (s->serial != serial) return 1;
    }
    return 0;
}

/* The rules of the current state, then the machine's. */
static void gs_rules(e_engine *e, int stack, int kind, unsigned arg, e_fx t0, e_fx t1,
                     int activator)
{
    e_logic *l = e_logic__get(e);
    const e_gs_frame *f = gs_top(&l->stacks[stack]);
    const e_gs_state *st = &l->data->states[f->state];
    const e_gs_machine *m = &l->data->machines[f->machine];
    if (gs_rule_list(e, stack, st->first_rule, st->nrules, kind, arg, t0, t1, activator)) return;
    (void)gs_rule_list(e, stack, m->first_rule, m->nrules, kind, arg, t0, t1, activator);
}

void e_gs__deliver(e_engine *e, const e_logic_item *it)
{
    e_logic *l = e_logic__get(e);
    int s;
    for (s = 0; s < E_MAX_GS_STACKS; s++) {
        const e_gs_frame *f = gs_top(&l->stacks[s]);
        if (f == NULL || f->machine != it->target) continue;
        gs_rules(e, s, it->kind == E_ITEM_VAR ? E_GS_ON_VAR : E_GS_ON_OUTPUT, it->input, 0, 0,
                 it->activator == E_LOGIC_NONE ? -1 : (int)it->activator);
        return;
    }
}

void e_gs__tick(e_engine *e, e_fx dt)
{
    e_logic *l = e_logic__get(e);
    int s;
    for (s = 0; s < E_MAX_GS_STACKS; s++) {
        e_gs_frame *f = gs_top(&l->stacks[s]);
        e_fx t0;
        if (f == NULL) continue;
        t0 = f->time;
        f->time = t0 > E_FX_MAX - dt ? E_FX_MAX : t0 + dt;
        gs_rules(e, s, E_GS_AFTER, 0, t0, f->time, -1);
    }
}

void e_gs__start(e_engine *e)
{
    e_logic *l = e_logic__get(e);
    int k;
    for (k = 0; k < l->data->nroots; k++) gs_push(e, k, l->data->roots[k]);
}

/* ------------------------------------------------------------------------- */
/* Reading                                                                   */
/* ------------------------------------------------------------------------- */

static e_gs_frame *gs_frame(e_engine *e, int stack)
{
    e_logic *l = e_logic__get(e);
    if (l == NULL || stack < 0 || stack >= E_MAX_GS_STACKS) return NULL;
    return gs_top(&l->stacks[stack]);
}

int e_logic_machine(e_engine *e, int stack)
{
    const e_gs_frame *f = gs_frame(e, stack);
    return f != NULL ? (int)f->machine : -1;
}

int e_logic_machine_state(e_engine *e, int stack)
{
    const e_gs_frame *f = gs_frame(e, stack);
    return f != NULL ? (int)f->state : -1;
}

static int gs_datum(const e_logic_data *d, unsigned first, unsigned n, int key, int32_t *value)
{
    unsigned k;
    for (k = 0; k < n; k++) {
        if (d->data[first + k].key == key) {
            *value = d->data[first + k].value;
            return 1;
        }
    }
    return 0;
}

int e_logic_state_data(e_engine *e, int stack, int key, int32_t *value)
{
    const e_gs_frame *f = gs_frame(e, stack);
    const e_logic_data *d;
    const e_gs_state *st;
    const e_gs_machine *m;
    if (f == NULL) return 0;
    d = e_logic_get_data(e);
    st = &d->states[f->state];
    m = &d->machines[f->machine];
    return gs_datum(d, st->first_datum, st->ndata, key, value) ||
           gs_datum(d, m->first_datum, m->ndata, key, value);
}
