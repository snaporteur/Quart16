/*
 * g_vehicle.c - cars. STUB written by task T11 so that game.c builds and
 * runs against the g_vehicle.h contract; task T13 replaces it.
 *
 * The pool exists (it is the RAM the real module uses), but g_vehicle_spawn
 * always fails, so no car is ever active and every other call does nothing.
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation.
 * File-local names use the g_veh_ prefix (see game.h).
 */
#include "game.h"

#include <string.h>

static g_vehicle g_veh_pool[G_MAX_VEHICLES];

void g_vehicles_reset(void)
{
    int i;
    memset(g_veh_pool, 0, sizeof(g_veh_pool));
    for (i = 0; i < G_MAX_VEHICLES; i++) {
        g_veh_pool[i].driver = -1;
        g_veh_pool[i].brain.lane = G_LANE_NONE;
        g_veh_pool[i].brain.next_lane = G_LANE_NONE;
    }
}

int g_vehicle_spawn(e_engine *e, e_fx x, e_fx z, e_angle heading, uint8_t flags)
{
    (void)e;
    (void)x;
    (void)z;
    (void)heading;
    (void)flags;
    return -1;
}

int g_vehicle_remove(e_engine *e, int index)
{
    (void)e;
    (void)index;
    return 0;
}

g_vehicle *g_vehicle_get(int index)
{
    if (index < 0 || index >= G_MAX_VEHICLES) {
        return NULL;
    }
    return &g_veh_pool[index];
}

int g_vehicle_count(void)
{
    return 0;
}

void g_vehicle_step(e_engine *e, g_vehicle *v, const g_intent *in, e_fx dt)
{
    (void)e;
    (void)v;
    (void)in;
    (void)dt;
}

int g_vehicle_try_enter(e_engine *e, int ch_index)
{
    (void)e;
    (void)ch_index;
    return -1;
}

void g_vehicle_exit(e_engine *e, int v_index)
{
    (void)e;
    (void)v_index;
}

void g_vehicle_draw(e_engine *e)
{
    (void)e;
}
