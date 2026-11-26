/*
 * game.h - gameplay hooks (task T0 stub, task T8 owns it).
 *
 * The engine calls these from e_init and e_update (they are also declared in
 * e_engine.h, which is where the engine sees them). Game code uses the g_
 * prefix and only the public engine API.
 */
#ifndef GAME_H
#define GAME_H

#include "e_engine.h"

/* Called once at the end of e_init. */
void g_init(e_engine *e);

/* Called at every e_update with the same input and time step. */
void g_update(e_engine *e, const e_input *in, e_fx dt);

#endif /* GAME_H */
