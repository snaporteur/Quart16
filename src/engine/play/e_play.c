/*
 * e_play.c - the frame order, the events and the camera targets of the gameplay
 * modules (e_play.h). The vehicles and the AI are reached through the pointers
 * of e_play_internal.h, so that a game without them does not link them.
 */
#include "e_play_internal.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* Events                                                                    */
/* ------------------------------------------------------------------------- */

void e_play_set_listener(e_engine *e, e_play_listener_fn listener, void *user)
{
    e_play *p = e_engine_play(e);
    p->listener = listener;
    p->user = user;
}

void e_play__emit(e_engine *e, int kind, int actor, int other, int vehicle, int32_t value)
{
    e_play *p = e_engine_play(e);
    e_play_event ev;

    ev.kind = (uint8_t)kind;
    ev.actor = (int8_t)actor;
    ev.other = (int8_t)other;
    ev.vehicle = (int8_t)vehicle;
    ev.value = value;
    if (p->vehicles != NULL) {
        p->vehicles->ops->react(e, &ev);
    }
    if (p->ai != NULL) {
        p->ai_ops->react(e, &ev);
    }
    if (p->logic_react != NULL) {
        p->logic_react(e, &ev);
    }
    if (p->listener != NULL) {
        p->listener(e, &ev, p->user);
    }
}

/* ------------------------------------------------------------------------- */
/* Frame                                                                     */
/* ------------------------------------------------------------------------- */

/* Step 2 of the frame order: the actors on foot, in pool order. */
static void e_play_actors(e_engine *e, e_fx dt, int frozen, const e_play_hooks *hooks)
{
    const e_play *p = e_engine_play(e);
    const e_actors *m = p->actors;
    const unsigned oneshot = E_INTENT_ONESHOT | (unsigned)m->cfg->oneshot;
    int i;

    for (i = 0; i < m->cfg->capacity; i++) {
        e_actor *a = &m->items[i];
        int use, handled = 0;
        if ((a->flags & (E_ACTOR_ACTIVE | E_ACTOR_IN_VEHICLE)) != E_ACTOR_ACTIVE ||
            i == frozen) {
            continue;
        }
        if (a->flags & E_ACTOR_DEAD) {
            /* A corpse only falls; its intent is ignored. */
            memset(&a->intent, 0, sizeof(a->intent));
            e_actor_step(e, a, &a->intent, dt);
            continue;
        }
        e_actor_step(e, a, &a->intent, dt);
        if (a->body.on_ground &&
            e_world_in_water(e_engine_world(e), a->body.x, a->body.y, a->body.z)) {
            e_actor_drown(e, i);
            continue;
        }
        if (hooks != NULL && hooks->actor_acted != NULL) {
            handled = hooks->actor_acted(e, i, hooks->user);
        }
        /* Consumed before entering: the vehicle's step of this frame must not
         * read the same USE as "get out". */
        use = (a->intent.buttons & E_INTENT_USE) != 0;
        a->intent.buttons = (uint16_t)(a->intent.buttons & ~oneshot);
        if (use && !handled && p->vehicles != NULL) {
            p->vehicles->ops->try_enter(e, i);
        }
    }
}

void e_play_update(e_engine *e, e_fx dt, int frozen, const e_play_hooks *hooks)
{
    const e_play *p = e_engine_play(e);

    if (p->ai != NULL) {
        p->ai_ops->update(e, dt);
    }
    if (p->actors != NULL) {
        e_play_actors(e, dt, frozen, hooks);
    }
    if (hooks != NULL && hooks->actors_done != NULL) {
        hooks->actors_done(e, dt, hooks->user);
    }
    if (p->vehicles != NULL) {
        p->vehicles->ops->update(e, dt, frozen);
    }
    e_actors_tick(e, dt);
}

void e_play_draw(e_engine *e)
{
    const e_play *p = e_engine_play(e);

    e_actors_draw(e);
    if (p->vehicles != NULL) {
        p->vehicles->ops->draw(e);
    }
}

void e_play_reset(e_engine *e)
{
    const e_play *p = e_engine_play(e);

    e_actors_reset(e);
    if (p->vehicles != NULL) {
        p->vehicles->ops->reset(e);
    }
    if (p->ai != NULL) {
        p->ai_ops->reset(e);
    }
}

/* ------------------------------------------------------------------------- */
/* Camera                                                                    */
/* ------------------------------------------------------------------------- */

e_cam_target e_play_camera_target(e_engine *e, int actor, e_fx foot_dist)
{
    const e_play *p = e_engine_play(e);
    const e_actor *a = e_actor_get(e, actor);
    e_cam_target t;

    memset(&t, 0, sizeof(t));
    if (a == NULL || !(a->flags & E_ACTOR_ACTIVE)) {
        return t;
    }
    if ((a->flags & E_ACTOR_IN_VEHICLE) && p->vehicles != NULL) {
        const e_vehicle *v = &p->vehicles->items[a->vehicle];
        const e_vehicle_type *type = e_play__vehicle_type(p->vehicles, v);
        t.head = e_v3(v->body.x, v->body.y + type->cam_height, v->body.z);
        t.heading = v->heading;
        t.dist = type->cam_dist;
    } else {
        const e_actor_type *type = e_play__actor_type(p->actors, a);
        /* A dead actor lies on the floor: look down at the body. */
        e_fx head = (a->flags & E_ACTOR_DEAD) ? type->dead_head : type->head;
        t.head = e_v3(a->body.x, a->body.y + head, a->body.z);
        t.heading = a->heading;
        t.dist = foot_dist;
    }
    return t;
}
