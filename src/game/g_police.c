/*
 * g_police.c - the police (g_police.h). One raycast per frame at most, for the sight
 * of one officer in turn; the orders and the spawns every G_POLICE_PERIOD.
 */
#include "game.h"
#include "data.h"

#include <string.h>

/* Heat of each crime. */
static const uint8_t g_police_crimes[G_CRIME_COUNT] = {
    [G_CRIME_SHOT] = 3,          [G_CRIME_HURT] = 30,          [G_CRIME_KILL] = 45,
    [G_CRIME_HURT_OFFICER] = 60, [G_CRIME_KILL_OFFICER] = 60, [G_CRIME_STEAL] = 25,
};

/* What a level brings. The heat cools by G_POLICE_COOL a second down to the heat of
 * the level, so a crime now and then never brings a star. */
typedef struct g_police_level {
    uint16_t heat;      /* from this heat on */
    uint8_t  officers;  /* at once, drivers included */
    uint8_t  cars;      /* of them, how many may be at the wheel */
    uint8_t  ammo;
    uint16_t weapon;    /* the object of a role, a weapon of the pool (g_weapon_of_prefab) */
} g_police_level;

/* The weapons are the roles `police_weapon` and `police_heavy_weapon` of
 * project.json: objects of the pool `weapon`; without one, the officers come
 * unarmed. */
static const g_police_level g_police_levels[G_POLICE_MAX_LEVEL + 1] = {
    { 0, 0, 0, 0, E_NO_PREFAB },
    { 60, 1, 0, 120, DATA_OBJECT_POLICE_WEAPON },
    { 150, 2, 1, 120, DATA_OBJECT_POLICE_WEAPON },
    { 250, 2, 1, 250, DATA_OBJECT_POLICE_HEAVY_WEAPON },
};

#define G_POL_MAX_HEAT 300
E_STATIC_ASSERT(DATA_OUT_ON_WANTED3 - DATA_OUT_ON_WANTED0 == G_POLICE_MAX_LEVEL,
                classes_json_has_an_output_per_level);
/* Places tried for a car before an officer comes on foot: few points of the lanes are
 * both near and out of view. */
#define G_POL_CAR_TRIES 8

static struct {
    e_fx    unseen;     /* s since an officer saw the player, or its last crime */
    e_fx    lose;       /* s since the last fall of the level, or since it was seen */
    e_fx    period;     /* s until the next round of orders */
    e_fx    cool;       /* s since the heat last cooled */
    int16_t heat;
    uint8_t level, told;/* the level; what OnWanted last said */
    uint8_t cursor;     /* the actor slot whose sight is next */
    int8_t  thrown;     /* vehicle somebody was thrown out of, this frame */
} g_pol;

void g_police_reset(void)
{
    memset(&g_pol, 0, sizeof(g_pol));
    g_pol.thrown = -1;
}

int g_police_heat(void)
{
    return g_pol.heat;
}

int g_police_wanted(void)
{
    return g_pol.level;
}

void g_police_set_wanted(int level)
{
    level = level < 0 ? 0 : level > G_POLICE_MAX_LEVEL ? G_POLICE_MAX_LEVEL : level;
    g_pol.level = (uint8_t)level;
    g_pol.heat = (int16_t)g_police_levels[level].heat;
    g_pol.unseen = 0;
    g_pol.lose = 0;
}

void g_police_crime(int crime)
{
    int heat = g_pol.heat + g_police_crimes[crime];
    g_pol.heat = (int16_t)(heat > G_POL_MAX_HEAT ? G_POL_MAX_HEAT : heat);
    while (g_pol.level < G_POLICE_MAX_LEVEL &&
           g_pol.heat >= (int)g_police_levels[g_pol.level + 1].heat) {
        g_pol.level++;
    }
    g_pol.unseen = 0;
    g_pol.lose = 0;
}

/* ------------------------------------------------------------------------- */
/* Officers                                                                  */
/* ------------------------------------------------------------------------- */

/* An actor of the pool `police`, on duty or not. */
static int g_pol_is_officer(const e_actor *a)
{
    const e_type_pool *p = &g_actors_config.pools[G_POOL_POLICE];
    return a->type >= p->first && a->type < p->first + p->count;
}

static int g_pol_on_duty(const e_actor *a)
{
    return (a->flags & (E_ACTOR_ACTIVE | G_POLICE_ON_DUTY)) ==
           (E_ACTOR_ACTIVE | G_POLICE_ON_DUTY);
}

/* Gives a vehicle of the police back to the spawner. */
static void g_pol_leave_car(e_engine *e, int vehicle)
{
    e_vehicle *v = e_vehicle_get(e, vehicle);
    if (v != NULL && !(v->flags & E_VEHICLE_LAST_DRIVEN)) {
        v->flags = (uint8_t)(v->flags & ~E_VEHICLE_PERSISTENT);
    }
}

/* The officer is off duty: a walker or a driver (or a corpse) of the spawner. */
static void g_pol_release(e_engine *e, int i)
{
    e_actor *a = e_actor_get(e, i);
    a->flags = (uint8_t)(a->flags & ~(G_POLICE_ON_DUTY | E_ACTOR_PERSISTENT));
    g_weapon_select(i, G_WPN_NONE);
    (void)e_ai_order(e, i, E_AI_ORDER_WANDER, 0, 0, -1, 0);
    if (a->flags & E_ACTOR_IN_VEHICLE) g_pol_leave_car(e, a->vehicle);
}

/* Brings an officer, at the wheel when `car`; returns its slot, or -1. */
static int g_pol_bring(e_engine *e, int car)
{
    const uint8_t flags = E_ACTOR_PERSISTENT | G_POLICE_ON_DUTY;
    const int type = e_ai_pick_type(e, 0, &g_actors_config.pools[G_POOL_POLICE]);
    if (type < 0) return -1;
#if DATA_POOL_CAR_COUNT > 0
    if (car) {
        int vehicle = e_ai_pick_type(e, 1, &g_vehicles_config.pools[G_POOL_POLICE_CAR]);
        return vehicle < 0 ? -1 : e_ai_spawn_driver(e, vehicle, type, flags);
    }
#endif
    return car ? -1 : e_ai_spawn_walker(e, type, flags);
}

/* The sight of one officer. */
static void g_pol_look(e_engine *e, const e_actor *p)
{
    int n = e_actor_capacity(e), k;
    for (k = 0; k < n; k++) {
        const e_actor *a = e_actor_get(e, g_pol.cursor);
        int i = g_pol.cursor;
        g_pol.cursor = (uint8_t)(i + 1 >= n ? 0 : i + 1);
        if (!g_pol_on_duty(a) || !e_actor_alive(a)) continue;
        if (e_fxabs(a->body.x - p->body.x) < G_POLICE_SIGHT &&
            e_fxabs(a->body.z - p->body.z) < G_POLICE_SIGHT &&
            !e_world_raycast(e_engine_world(e),
                             e_v3(a->body.x, a->body.y + G_WPN_MUZZLE_Y, a->body.z),
                             e_v3(p->body.x, p->body.y + G_WPN_MUZZLE_Y, p->body.z), NULL)) {
            g_pol.unseen = 0;
            g_pol.lose = 0;
        }
        return;
    }
}

/* The orders, who is released and who comes. */
static void g_pol_round(e_engine *e, const e_actor *p)
{
    const g_police_level *l = &g_police_levels[g_pol.level];
    int i, k, officers = 0, cars = 0;
    for (i = 0; i < e_actor_capacity(e); i++) {
        const e_actor *a = e_actor_get(e, i);
        if (!g_pol_on_duty(a)) continue;
        if (g_pol.level == 0 || !e_actor_alive(a) ||
            e_fxabs(a->body.x - p->body.x) > G_POLICE_DROP_DIST ||
            e_fxabs(a->body.z - p->body.z) > G_POLICE_DROP_DIST) {
            g_pol_release(e, i);
            continue;
        }
        officers++;
        cars += (a->flags & E_ACTOR_IN_VEHICLE) != 0;
        if (e_ai_order_kind(e, i) != E_AI_ORDER_ATTACK ||
            e_ai_order_target(e, i) != g_player_index() ||
            e_ai_order_state(e, i) != E_AI_ORDER_BUSY) {
            (void)e_ai_order(e, i, E_AI_ORDER_ATTACK, 0, 0, g_player_index(), 0);
        }
    }
    if (officers >= l->officers || g_pol.unseen > G_POLICE_SEARCH_TIME) return;
    i = -1;
    for (k = 0; cars < l->cars && i < 0 && k < G_POL_CAR_TRIES; k++) i = g_pol_bring(e, 1);
    if (i < 0) i = g_pol_bring(e, 0);
    if (i >= 0) {
        g_weapon_give(i, g_weapon_of_prefab(l->weapon), l->ammo);
        (void)e_ai_order(e, i, E_AI_ORDER_ATTACK, 0, 0, g_player_index(), 0);
    }
}

/* ------------------------------------------------------------------------- */
/* Events and frame                                                          */
/* ------------------------------------------------------------------------- */

void g_police_on_event(e_engine *e, const e_play_event *ev)
{
    const int player = g_player_index();
    const e_actor *a = e_actor_get(e, ev->actor);
    switch (ev->kind) {
    case E_PLAY_ACTOR_HURT:
    case E_PLAY_ACTOR_DIED: {
        const int died = ev->kind == E_PLAY_ACTOR_DIED;
        if (ev->actor == player) {
            if (died) g_police_set_wanted(0);
        } else if (player >= 0 && ev->other == player) {
            if (g_pol_is_officer(a)) {
                g_police_crime(died ? G_CRIME_KILL_OFFICER : G_CRIME_HURT_OFFICER);
            } else {
                g_police_crime(died ? G_CRIME_KILL : G_CRIME_HURT);
            }
        }
        break;
    }
    case E_PLAY_VEHICLE_LEFT:
        if (ev->actor == player) break;
        g_pol.thrown = ev->vehicle;
        if (g_pol_on_duty(a)) g_pol_leave_car(e, ev->vehicle);
        break;
    case E_PLAY_VEHICLE_ENTERED:
        if (ev->actor == player && ev->vehicle == g_pol.thrown) g_police_crime(G_CRIME_STEAL);
        break;
    default:
        break;
    }
}

void g_police_update(e_engine *e, e_fx dt)
{
    const e_actor *p = g_player();
    g_pol.thrown = -1;
    if (dt <= 0) return;
    g_pol.cool += dt;
    while (g_pol.cool >= E_FX_ONE) {
        const int floor = g_police_levels[g_pol.level].heat;
        g_pol.cool -= E_FX_ONE;
        g_pol.heat = (int16_t)(g_pol.heat - G_POLICE_COOL > floor ? g_pol.heat - G_POLICE_COOL
                                                                  : floor);
    }
    if (g_pol.level > 0) {
        g_pol.unseen = e_fxmin(g_pol.unseen + dt, E_FX(1000));
        g_pol.lose += dt;
        g_pol_look(e, p);
        if (g_pol.lose > G_POLICE_LOSE_TIME) {
            g_pol.lose = 0;
            g_pol.level--;
            g_pol.heat = (int16_t)g_police_levels[g_pol.level].heat;
        }
    }
    g_pol.period -= dt;
    if (g_pol.period <= 0) {
        g_pol.period = G_POLICE_PERIOD;
        g_pol_round(e, p);
    }
    if (g_pol.level != g_pol.told) {
        g_pol.told = g_pol.level;
        e_logic_fire(e, 0, DATA_OUT_ON_WANTED0 + g_pol.level, 0, 0);
    }
}
