/*
 * game_unity.h - builds the whole game (src/game: game.c and every g_*.c
 * module) into a test, by inclusion: neither is linked into the tests
 * (CMakeLists.txt), and including them gives the test the real g_init / g_update hooks and
 * access to the modules' static state through their accessors.
 *
 * Include it after the game data the test runs on, e.g.
 *     #include "small/data.c"
 *     #include "game_unity.h"
 * The data.h of that data then wins over the root one (same include guard).
 * The modules form one translation unit here, which is why their file-local
 * names carry a module prefix (game.h). A new g_*.c module is added below.
 */
#ifndef GAME_UNITY_H
#define GAME_UNITY_H

#include "../src/game/game.c"
#include "../src/game/g_character.c"
#include "../src/game/g_vehicle.c"
#include "../src/game/g_ai.c"
#include "../src/game/g_weapon.c"
#include "../src/game/g_hud.c"
#include "../src/game/g_cutscene.c"

#endif /* GAME_UNITY_H */
