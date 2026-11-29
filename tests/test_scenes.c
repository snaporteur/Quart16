/*
 * test_scenes.c - scenes (docs/formats.md) on the
 * small test project: the test map and the test room.
 *
 * The test map has a door (object `door`, zone tagged door) at (6, 58) m
 * leading to the spawn `start` of the room; the room has one at (16, 14) m
 * back to the spawn `from_room` of the map. Checks the scene table of the
 * data, e_set_scene, and g_scene_switch through the doors: only the player's
 * state goes along, the camera uses the room's distance (3 m).
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"
#include "game_unity.h"

#include <string.h>

static e_color g_frame[E_SCREEN_W * E_SCREEN_H];

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    memcpy(g_frame + (size_t)y * E_SCREEN_W, pixels, sizeof(e_color) * E_SCREEN_W * (size_t)h);
}

/* One frame with USE pressed (pressed = 1) or nothing. */
static void step(e_engine *e, int use)
{
    e_input in;
    in.held = use ? G_BTN_USE : 0u;
    in.pressed = in.held;
    e_update(e, &in, E_FX_FRAC(1, 30));
}

static int active_characters(e_engine *e)
{
    int i, n = 0;
    for (i = 0; i < G_MAX_CHARACTERS; i++) n += (e_actor_get(e, i)->flags & E_ACTOR_ACTIVE) != 0;
    return n;
}

E_TEST(the_data_lists_every_scene)
{
    const e_game_data *room = g_game_data.scenes[DATA_SCENE_TEST_ROOM];
    E_CHECK_EQ_INT(g_game_data.nscenes, DATA_SCENE_COUNT);
    E_CHECK(g_game_data.scenes[DATA_SCENE_TEST] == &g_game_data);
    E_CHECK(room == &g_scene_test_room);
    E_CHECK(room->scenes == g_game_data.scenes);
    E_CHECK_EQ_INT(g_game_data.scene, DATA_SCENE_TEST);
    E_CHECK_EQ_INT(room->scene, DATA_SCENE_TEST_ROOM);
    /* Shared assets, own world. The room has no fog: it shares the palette. */
    E_CHECK(room->materials == g_game_data.materials && room->prefabs == g_game_data.prefabs);
    E_CHECK(room->palettes == g_game_data.palettes);
    E_CHECK(room->chunks != g_game_data.chunks);
    E_CHECK_EQ_INT(room->chunks_w, 1);
    E_CHECK_EQ_INT(room->camera_dist, E_FX(3));
    E_CHECK_EQ_INT(g_game_data.camera_dist, 0);
    E_CHECK(room->roads == NULL);
    /* The default spawn of the start scene is the project's (`start`). */
    E_CHECK_EQ_INT(g_game_data.nspawns, 2);
    E_CHECK_EQ_INT(g_game_data.spawns[DATA_SPAWN_TEST_START].pos[0], g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(room->spawn_pos[0], E_FX(16));
    E_CHECK_EQ_INT(room->spawn_pos[2], E_FX(18));
}

E_TEST(set_scene_needs_the_same_game)
{
    static e_game_data other;
    e_engine *e = e_init(&g_game_data);
    E_REQUIRE(e != NULL);
    other = g_scene_test_room;
    other.meshes = NULL;
    E_CHECK(!e_set_scene(e, &other));
    E_CHECK(!e_set_scene(e, NULL));
    E_CHECK(e_engine_world(e)->data == &g_game_data);
    E_CHECK(e_set_scene(e, &g_scene_test_room));
    E_CHECK(e_engine_world(e)->data == &g_scene_test_room);
    E_CHECK_EQ_INT(e_engine_world(e)->chunks_w, 1);
}

E_TEST(doors_take_only_the_player_along)
{
    e_engine *e = e_init(&g_game_data);
    e_actor *p;
    int i, others;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 1);
    for (i = 0; i < 90; i++) step(e, 0); /* the AI fills the map */
    others = active_characters(e) - 1;
    p = g_player();
    p->health = 40;
    arms_of(p)->ammo[0] = 7;
    /* USE away from the door: nothing happens. */
    step(e, 1);
    E_CHECK(e_engine_world(e)->data == &g_game_data);

    /* At the door, USE takes the player to the room's start. */
    g_place(e, E_FX(6), E_FX(58), 0);
    step(e, 0);
    step(e, 1);
    p = g_player();
    E_CHECK(e_engine_world(e)->data == &g_scene_test_room);
    E_CHECK_EQ_INT(p->body.x, E_FX(16));
    E_CHECK_EQ_INT(p->body.z, E_FX(18));
    E_CHECK_EQ_INT(p->health, 40);
    E_CHECK_EQ_INT(arms_of(p)->ammo[0], 7);
    E_CHECK_EQ_INT(active_characters(e), 1);
    for (i = 0; i < G_MAX_VEHICLES; i++) E_CHECK(!(e_vehicle_get(e, i)->flags & E_VEHICLE_ACTIVE));
    printf("  %d other characters left behind\n", others);
    /* The room's camera: 3 m from the head. */
    for (i = 0; i < 30; i++) step(e, 0);
    E_CHECK(g_get_state()->cam.dist <= E_FX(3));
    e_render(e, present_band, NULL);
    E_CHECK_EQ_INT(e_get_stats(e)->tris_dropped, 0);
    E_CHECK(g_frame[0] == g_scene_test_room.sky_color);

    /* And back through the room's door, to `from_room` on the map. */
    g_place(e, E_FX(16), E_FX(14), 0);
    step(e, 0);
    step(e, 1);
    p = g_player();
    E_CHECK(e_engine_world(e)->data == &g_game_data);
    E_CHECK_EQ_INT(p->body.x, g_game_data.spawns[DATA_SPAWN_TEST_FROM_ROOM].pos[0]);
    E_CHECK_EQ_INT(p->body.z, g_game_data.spawns[DATA_SPAWN_TEST_FROM_ROOM].pos[2]);
    E_CHECK_EQ_INT(p->heading, E_ANGLE_HALF);
    E_CHECK_EQ_INT(p->health, 40);
    E_CHECK_EQ_INT(g_get_state()->cam.full_dist, G_CAM_DIST);
    /* An invalid scene or spawn changes nothing. */
    E_CHECK(!g_scene_switch(e, DATA_SCENE_COUNT, 0));
    E_CHECK(!g_scene_switch(e, DATA_SCENE_TEST_ROOM, 5));
    E_CHECK(e_engine_world(e)->data == &g_game_data);
}


