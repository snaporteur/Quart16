/*
 * test_save.c - saving and loading (e_save.h, g_save.c) on the small test map:
 * the blob goes through a store in RAM that stands for the platform, and comes
 * back with the gamestates, the entities and the player as they were; a
 * damaged blob, or one of other data, is refused and changes nothing.
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"
#include "game_unity.h"

#include <string.h>

/* ------------------------------------------------------------------------- */
/* The platform: one blob in RAM                                             */
/* ------------------------------------------------------------------------- */

static uint8_t  s_store[8192];
static int32_t  s_len = -1;     /* -1: nothing stored */
static int      s_writes;
static int      s_full;         /* 1: the platform refuses to write */

int e_platform_save_write(const void *bytes, uint32_t len)
{
    if (s_full || len > sizeof(s_store)) return 0;
    memcpy(s_store, bytes, len);
    s_len = (int32_t)len;
    s_writes++;
    return 1;
}

int32_t e_platform_save_read(void *buf, uint32_t max)
{
    uint32_t n;
    if (s_len < 0) return -1;
    n = (uint32_t)s_len < max ? (uint32_t)s_len : max;
    memcpy(buf, s_store, n);
    return (int32_t)n;
}

static void forget(void)
{
    s_len = -1;
    s_writes = 0;
    s_full = 0;
}

/* ------------------------------------------------------------------------- */
/* The game                                                                  */
/* ------------------------------------------------------------------------- */

static void step(e_engine *e, int use)
{
    e_input in;
    in.held = in.pressed = use ? G_BTN_USE : 0u;
    e_update(e, &in, E_FX_FRAC(1, 30));
}

static void steps(e_engine *e, int n)
{
    while (n-- > 0) step(e, 0);
}

static e_engine *game(void)
{
    e_engine *e = e_init(&g_game_data);
    e_ai_set_enabled(e, 0);
    forget();
    steps(e, 2);
    return e;
}

/* The phone starts mission 1 (its loadgroup brings two guards). */
static void phone(e_engine *e)
{
    g_place(e, E_FX(40), E_FX(62), 0);
    step(e, 0);
    step(e, 1);
    step(e, 0);
}

static int32_t value(e_engine *e, int ent)
{
    return *e_logic_value(e, ent);
}

E_TEST(the_blob_has_its_header_and_one_size)
{
    e_engine *e = game();
    uint32_t size = e_save_size(e, &g_save_config);
    uint32_t magic, crc;
    E_REQUIRE(e_save_write(e, &g_save_config) == E_SAVE_OK);
    E_CHECK_EQ_INT(s_len, (int32_t)size);
    E_CHECK(size > E_SAVE_HEADER && size < 4096);
    memcpy(&magic, s_store, 4);
    E_CHECK_EQ_INT(magic, E_SAVE_MAGIC);
    E_CHECK(memcmp(s_store, "TSAV", 4) == 0);
    /* The CRC is the CRC-32 of the rest. */
    memcpy(&crc, s_store + 16, 4);
    memset(s_store + 16, 0, 4);
    E_CHECK(crc != e_save_crc32(s_store, size));
    memcpy(s_store + 16, &crc, 4);
    E_CHECK_EQ_INT(e_save_crc32((const uint8_t *)"123456789", 9), 0xCBF43926u);
    /* Whatever happened, it stays the same size. */
    phone(e);
    E_CHECK_EQ_INT(e_save_size(e, &g_save_config), size);
    E_CHECK_EQ_INT(e_save_check(e, &g_save_config), E_SAVE_OK);
    printf("  save of the small map: %u B\n", (unsigned)size);
}

E_TEST(a_loaded_game_is_where_it_was_saved)
{
    e_engine *e = game();
    e_actor *p;
    int32_t deadline;
    phone(e);
    E_REQUIRE(e_logic_machine(e, 0) == DATA_GAMESTATE_MISSION_01);
    e_actor_kill(e, e_play_spawned(e, DATA_ENT_TEST_GUARD_1), g_player_index());
    steps(e, 2);
    E_REQUIRE(e_logic_var(e, DATA_VAR_MISSION_01_KILLS) == 1);
    arm_player();
    g_weapon_select(g_player_index(), G_WPN_RIFLE);
    g_place(e, E_FX(33), E_FX(26), E_ANGLE_DEG(90));
    g_player()->health = 64;
    steps(e, 2);
    deadline = value(e, DATA_ENT_TEST_DEADLINE);

    E_REQUIRE(e_save_write(e, &g_save_config) == E_SAVE_OK);

    /* Then everything changes. */
    e_actor_kill(e, e_play_spawned(e, DATA_ENT_TEST_GUARD_2), g_player_index());
    steps(e, 2);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), DATA_GS_STATE_MISSION_01_REPORT);
    g_weapon_arms(g_player_index())->ammo[0] = 3;
    E_REQUIRE(g_scene_switch(e, DATA_SCENE_TEST_ROOM, 0));
    steps(e, 30);

    /* Back. */
    E_REQUIRE(e_save_load(e, &g_save_config) == E_SAVE_OK);
    steps(e, 2);
    p = g_player();
    E_CHECK_EQ_INT(e_engine_world(e)->data->scene, DATA_SCENE_TEST);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_MISSION_01);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), DATA_GS_STATE_MISSION_01_FIGHT);
    E_CHECK_EQ_INT(e_logic_var(e, DATA_VAR_MISSION_01_KILLS), 1);
    E_CHECK(e_logic_group_loaded(e, DATA_GROUP_TEST_MISSION_01));
    /* The timer went on from where it was (the frames since). */
    E_CHECK(value(e, DATA_ENT_TEST_DEADLINE) < deadline &&
            value(e, DATA_ENT_TEST_DEADLINE) > deadline - E_FX(1));
    /* The dead guard stays dead, the other one is brought back by its spawner. */
    E_CHECK_EQ_INT(e_play_spawned(e, DATA_ENT_TEST_GUARD_1), -1);
    E_CHECK(e_play_spawned(e, DATA_ENT_TEST_GUARD_2) >= 0);
    E_CHECK_EQ_INT(e_actor_count(e), 2);
    E_CHECK(e_fxabs(p->body.x - E_FX(33)) < E_FX_FRAC(1, 4));
    E_CHECK(e_fxabs(p->body.z - E_FX(26)) < E_FX_FRAC(1, 4));
    E_CHECK_EQ_INT(p->heading, E_ANGLE_DEG(90));
    E_CHECK_EQ_INT(p->health, 64);
    E_CHECK_EQ_INT(g_weapon_arms(g_player_index())->weapon, G_WPN_RIFLE);
    E_CHECK_EQ_INT(g_weapon_arms(g_player_index())->ammo[0], G_WPN_START_PISTOL_AMMO);
    E_CHECK_EQ_INT(g_weapon_arms(g_player_index())->ammo[1], G_WPN_START_RIFLE_AMMO);
    E_CHECK_EQ_INT(e_logic_dropped(e), 0);
    /* And the mission goes on from there. */
    e_actor_kill(e, e_play_spawned(e, DATA_ENT_TEST_GUARD_2), g_player_index());
    steps(e, 2);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), DATA_GS_STATE_MISSION_01_REPORT);
}

E_TEST(a_damaged_or_foreign_save_is_refused_and_changes_nothing)
{
    e_engine *e = game();
    uint8_t good[8192];
    int32_t len, k;
    uint32_t other;
    E_REQUIRE(e_save_write(e, &g_save_config) == E_SAVE_OK);   /* story, no mission */
    len = s_len;
    memcpy(good, s_store, (size_t)len);
    phone(e);
    E_REQUIRE(e_logic_machine(e, 0) == DATA_GAMESTATE_MISSION_01);

    /* Every byte matters. */
    for (k = 0; k < len; k += 7) {
        memcpy(s_store, good, (size_t)len);
        s_store[k] ^= 0x10;
        E_CHECK(e_save_check(e, &g_save_config) != E_SAVE_OK);
        E_CHECK(e_save_load(e, &g_save_config) != E_SAVE_OK);
    }
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_MISSION_01);
    /* Another game data (its hash). */
    memcpy(s_store, good, (size_t)len);
    memcpy(&other, s_store + 8, 4);
    other ^= 1u;
    memcpy(s_store + 8, &other, 4);
    E_CHECK_EQ_INT(e_save_load(e, &g_save_config), E_SAVE_FOREIGN);
    /* Not a save, cut short, too long, nothing. */
    memcpy(s_store, good, (size_t)len);
    s_store[0] = 'X';
    E_CHECK_EQ_INT(e_save_check(e, &g_save_config), E_SAVE_FOREIGN);
    memcpy(s_store, good, (size_t)len);
    s_len = len - 4;
    E_CHECK_EQ_INT(e_save_check(e, &g_save_config), E_SAVE_CORRUPT);
    s_len = 10;
    E_CHECK_EQ_INT(e_save_check(e, &g_save_config), E_SAVE_FOREIGN);
    s_len = -1;
    E_CHECK_EQ_INT(e_save_load(e, &g_save_config), E_SAVE_NONE);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_MISSION_01);
    E_CHECK_EQ_INT(e_actor_count(e), 3);
    /* The good one still works. */
    memcpy(s_store, good, (size_t)len);
    s_len = len;
    E_CHECK_EQ_INT(e_save_load(e, &g_save_config), E_SAVE_OK);
    steps(e, 2);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_STORY);
    E_CHECK_EQ_INT(e_actor_count(e), 1);
}

E_TEST(the_player_saves_and_loads_with_its_inputs)
{
    e_engine *e = game();
    E_CHECK_EQ_INT(g_save_exists(), 0);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_SAVE), 0);
    e_logic_send(e, 0, DATA_IN_LOAD_GAME, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_STORY);   /* nothing to load */

    e_logic_send(e, 0, DATA_IN_SAVE_GAME, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(s_writes, 1);
    E_CHECK_EQ_INT(g_save_exists(), 1);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_SAVE), 1);

    phone(e);
    E_REQUIRE(e_logic_machine(e, 0) == DATA_GAMESTATE_MISSION_01);
    e_logic_send(e, 0, DATA_IN_LOAD_GAME, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_STORY);
    E_CHECK_EQ_INT(e_actor_count(e), 1);

    /* A dead player is not saved; a platform that cannot store says so. */
    e_actor_kill(e, g_player_index(), -1);
    e_logic_send(e, 0, DATA_IN_SAVE_GAME, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(s_writes, 1);
    steps(e, 150);   /* respawned */
    s_full = 1;
    e_logic_send(e, 0, DATA_IN_SAVE_GAME, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(s_writes, 1);
    E_CHECK_EQ_INT(g_save_exists(), 1);   /* the one before is still there */
}
