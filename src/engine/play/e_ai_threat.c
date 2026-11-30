/*
 * e_ai_threat.c - what frightens the walkers (e_ai.h, "Threats"). Once per frame
 * the few vehicles that may be a danger are listed, so that a walker only looks
 * at those.
 */
#include "e_ai_internal.h"

/* How much wider than its body a walker wants the way of a vehicle. */
#define E_THREAT_MARGIN E_FX_FRAC(2, 5)
/* A vehicle more than this above or below is on another level. */
#define E_THREAT_LEVEL E_FX(3)

/* 1 when the cell at (x, z) is for pedestrians only. */
static int e_threat_pavement(const e_world *w, e_fx x, e_fx z)
{
    return (e_world_cell_at_pos(w, x, z)->flags & (E_CELL_WALK | E_CELL_CROSSING)) ==
           E_CELL_WALK;
}

void e_ai__threats_update(e_engine *e)
{
    struct e_ai *ai = e_ai__module(e);
    const e_play *p = e_engine_play(e);
    const e_world *w = e_engine_world(e);
    int i, n = e_play__nvehicles(p);
    ai->nthreats = 0;
    for (i = 0; i < n && ai->nthreats < E_AI_MAX_THREATS; i++) {
        const e_vehicle *v = &p->vehicles->items[i];
        const e_vehicle_type *t;
        const e_actor *d;
        e_ai_threat *out;
        e_fx fast;
        int driven;
        if (!(v->flags & E_VEHICLE_ACTIVE) || e_fxabs(v->speed) < E_FX_ONE) {
            continue;       /* standing: nobody minds */
        }
        t = e_play__vehicle_type(p->vehicles, v);
        d = e_actor_get(e, v->driver);
        driven = d == NULL || d->ctrl != E_CTRL_AI;
        out = &ai->threats[ai->nthreats++];
        out->v = v;
        out->f = e_yaw_forward(v->heading);
        if (v->speed < 0) {
            out->f.x = -out->f.x;
            out->f.z = -out->f.z;
        }
        fast = e_fxmin(e_fxabs(v->speed), E_FX(40));
        out->reach = t->half_l + e_fxmul(fast, ai->cfg->dodge_time);
        out->half_w = t->half_w + E_THREAT_MARGIN;
        out->traffic = (uint8_t)!driven;
        out->pavement =
            (uint8_t)(driven && (e_threat_pavement(w, v->body.x, v->body.z) ||
                                 e_threat_pavement(w, v->body.x + e_fxmul(out->f.x, t->half_l),
                                                   v->body.z + e_fxmul(out->f.z, t->half_l))));
    }
}

int e_ai__threat_of(e_engine *e, const e_actor *a, const e_ai_threat **from)
{
    const struct e_ai *ai = e_ai__module(e);
    int i, found = E_AI_SAFE;
    for (i = 0; i < ai->nthreats; i++) {
        const e_ai_threat *t = &ai->threats[i];
        e_fx x = a->body.x - t->v->body.x, z = a->body.z - t->v->body.z;
        e_fx far = e_fxmax(t->reach, ai->cfg->flee_vehicle_dist) + E_FX(2);
        e_fx ahead, side;
        /* Most are nowhere near: no multiplication for those. */
        if (x > far || x < -far || z > far || z < -far ||
            e_fxabs(a->body.y - t->v->body.y) > E_THREAT_LEVEL) {
            continue;
        }
        ahead = e_fxmul(x, t->f.x) + e_fxmul(z, t->f.z);
        side = e_fxabs(e_fxmul(x, t->f.z) - e_fxmul(z, t->f.x));
        if (ahead > 0 && ahead < t->reach + a->body.half_w && side < t->half_w + a->body.half_w &&
            /* The traffic stays on the road: no fear of it on the pavement, even
             * where a car that turns faces it. */
            !(t->traffic && e_threat_pavement(e_engine_world(e), a->body.x, a->body.z))) {
            *from = t;
            return E_AI_HIT_SOON;
        }
        if (t->pavement && e_ai__within(x, z, 0, 0, ai->cfg->flee_vehicle_dist)) {
            *from = t;
            found = E_AI_CHASED;
        }
    }
    return found;
}
