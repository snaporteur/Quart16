/*
 * g_ai.c - pedestrian and driver brains, spawner. STUB written by task T11
 * so that game.c builds and runs against the g_ai.h contract; task T14
 * replaces it.
 *
 * Nothing is spawned and no brain thinks: every character keeps its intent.
 *
 * Same rules as src/: C99, fixed point only (no float), no heap allocation.
 * File-local names use the g_ai_ prefix (see game.h).
 */
#include "game.h"

void g_ai_init(e_engine *e)
{
    (void)e;
}

void g_ai_update(e_engine *e, e_fx dt)
{
    (void)e;
    (void)dt;
}

void g_ai_think(e_engine *e, g_character *ch)
{
    (void)e;
    (void)ch;
}

void g_ai_drive(e_engine *e, g_vehicle *v, g_character *driver)
{
    (void)e;
    (void)v;
    (void)driver;
}
