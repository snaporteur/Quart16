/*
 * g_weapon.c - weapons (M6, task T17). See g_weapon.h for the model.
 *
 * CONTRACT STUB (chore/m6-contract): the API compiles and does the
 * bookkeeping that other modules rely on (give, next, the ammo fields), but
 * no shot is resolved yet: g_weapon_fire returns -2 and nothing is drawn.
 * Task T17 replaces this file.
 */
#include "game.h"
#include "data.h"

#include <string.h>

/* Stub table: T17 tunes the values and sets the prefabs. */
static const g_weapon_def g_wpn_defs[G_WPN_COUNT] = {
    { 0, 0, 0, 0, 0, 0 },
    { 25, 24, 120, E_FX(20), E_ANGLE_DEG(20), DATA_PREFAB_PLAYER },  /* pistol */
    { 20, 8, 300, E_FX(26), E_ANGLE_DEG(12), DATA_PREFAB_PLAYER },   /* rifle */
};

const g_weapon_def *g_weapon_get_def(int w)
{
    return (w > G_WPN_NONE && w < G_WPN_COUNT) ? &g_wpn_defs[w] : NULL;
}

void g_weapons_reset(void)
{
}

void g_weapon_give(g_character *ch, int w, int rounds)
{
    const g_weapon_def *d = g_weapon_get_def(w);
    uint32_t n;
    if (ch == NULL || d == NULL || rounds <= 0) {
        return;
    }
    n = (uint32_t)ch->ammo[w - 1] + (uint32_t)rounds;
    ch->ammo[w - 1] = (uint16_t)(n > d->max_ammo ? d->max_ammo : n);
    if (ch->weapon == G_WPN_NONE) {
        ch->weapon = (uint8_t)w;
    }
}

void g_weapon_next(g_character *ch)
{
    int i, w;
    if (ch == NULL) {
        return;
    }
    w = ch->weapon;
    for (i = 0; i < G_WPN_COUNT; i++) {
        w = (w + 1) % G_WPN_COUNT;
        if (w == G_WPN_NONE || ch->ammo[w - 1] > 0) {
            break;
        }
    }
    ch->weapon = (uint8_t)w;
}

void g_weapon_update(e_engine *e, e_fx dt)
{
    (void)e;
    (void)dt;
}

int g_weapon_fire(e_engine *e, int shooter)
{
    (void)e;
    (void)shooter;
    return -2;
}

void g_weapon_draw(e_engine *e)
{
    (void)e;
}
