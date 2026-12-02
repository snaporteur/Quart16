/*
 * test_cutscene.c - cutscenes (docs/formats.md) on
 * the small test map: the engine's player (e_cutscene_*), driven both by the
 * compiled cutscene `talk` (tests/assets/cutscenes/talk.cutscene.json) and by
 * cutscenes written here in C, and the game's side of it (g_cutscene.c).
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_text.h"

#include "small/data.c"
#include "game_unity.h"

#include <string.h>

#define W E_SCREEN_W
#define H E_SCREEN_H
#define STEP E_FX_FRAC(1, 4)

static e_color g_frame[W * H];

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    memcpy(g_frame + (size_t)y * W, pixels, sizeof(e_color) * W * (size_t)h);
}

static e_engine *start(void)
{
    e_engine *e = e_init(&g_game_data);
    arm_player();
    e_ai_set_enabled(e, 1);
    return e;
}

static const e_input *buttons(uint32_t held, uint32_t pressed)
{
    static e_input in;
    in.held = held;
    in.pressed = pressed;
    return &in;
}

/* n steps of 1/4 s without a button. */
static int run(e_engine *e, int n)
{
    int i, on = 1;
    for (i = 0; i < n; i++) on = e_cutscene_step(e, NULL, STEP);
    return on;
}

static void check_camera(e_engine *e, double x, double y, double z)
{
    const e_camera *c = e_engine_camera(e);
    E_CHECK_NEAR(c->pos.x / 65536.0, x, 0.01);
    E_CHECK_NEAR(c->pos.y / 65536.0, y, 0.01);
    E_CHECK_NEAR(c->pos.z / 65536.0, z, 0.01);
}

E_TEST(the_cutscene_is_compiled_for_its_scene_only)
{
    const e_cutscene *c;
    E_CHECK_EQ_INT(g_game_data.ncutscenes, DATA_CUTSCENE_COUNT);
    E_REQUIRE(g_game_data.ncutscenes == 1);
    c = &g_game_data.cutscenes[DATA_CUTSCENE_TALK];
    E_CHECK(g_scene_test_room.cutscenes == g_game_data.cutscenes);
    E_CHECK_EQ_INT(c->scene, DATA_SCENE_TEST);
    E_CHECK_EQ_INT(c->duration, E_FX(4));
    E_CHECK_EQ_INT(c->ncamera, 4);
    E_CHECK_EQ_INT(c->nactors, 3);
    E_CHECK_EQ_INT(c->nevents, 2);
    E_CHECK_EQ_INT(c->nsubtitles, 2);
    /* Actors are sorted by name: player, van, vendor. */
    E_CHECK_EQ_INT(c->actors[0].flags, E_CUT_ACTOR_PLAYER);
    E_CHECK_EQ_INT(c->actors[0].prefab, DATA_PLAYER_PREFAB);
    E_CHECK_EQ_INT(c->actors[1].prefab, DATA_PREFAB_CAR);
    E_CHECK_EQ_INT(c->actors[1].keys[0].anim, -1);
    E_CHECK_EQ_INT(c->actors[2].prefab, DATA_PREFAB_PEDESTRIAN);
    E_CHECK_EQ_INT(c->actors[2].keys[0].anim, DATA_ANIM_PEDESTRIAN_IDLE);
    E_CHECK_EQ_INT(c->actors[0].keys[1].anim, DATA_ANIM_PLAYER_WALK);
    E_CHECK(c->subtitles[0].speaker == NULL);
    E_CHECK(strcmp(c->subtitles[1].speaker, "Vendeur") == 0);
    E_CHECK_EQ_INT(c->subtitles[1].duration, 0);
}

E_TEST(play_refuses_what_it_cannot)
{
    e_engine *e = start();
    E_REQUIRE(e != NULL);
    E_CHECK(!e_cutscene_play(e, -1));
    E_CHECK(!e_cutscene_play(e, DATA_CUTSCENE_COUNT));
    E_CHECK(!e_cutscene_player(e, NULL, NULL));
    E_CHECK(!e_cutscene_step(e, NULL, STEP));
    E_CHECK(e_set_scene(e, &g_scene_test_room));
    E_CHECK(!e_cutscene_play(e, DATA_CUTSCENE_TALK)); /* another scene's */
    E_CHECK(e_set_scene(e, &g_game_data));
    E_CHECK(e_cutscene_play(e, DATA_CUTSCENE_TALK));
    E_CHECK(!e_cutscene_play(e, DATA_CUTSCENE_TALK)); /* already running */
    /* Changing scene ends it and forgets it. */
    E_CHECK(e_set_scene(e, &g_scene_test_room));
    E_CHECK(!e_cutscene_running(e));
    E_CHECK(!e_cutscene_player(e, NULL, NULL));
    E_CHECK_EQ_INT(e_cutscene_event(e), -1);
}

E_TEST(the_clock_drives_camera_events_waits_and_the_end)
{
    e_engine *e = start();
    e_vec3 pos;
    e_angle yaw;
    int i;
    E_REQUIRE(e != NULL);
    E_REQUIRE(e_cutscene_play(e, DATA_CUTSCENE_TALK));
    check_camera(e, 31, 3, 18); /* placed at once */
    E_CHECK(e_cutscene_running(e));

    /* t = 0.5: a quarter of a smooth move: 3 f^2 - 2 f^3 = 0.15625. */
    E_CHECK(run(e, 2));
    check_camera(e, 31 + 4 * 0.15625, 3, 18 + 2 * 0.15625);
    E_CHECK_EQ_INT(e_cutscene_event(e), -1);
    /* t = 1: halfway, and the first event. */
    E_CHECK(run(e, 2));
    check_camera(e, 33, 3, 19);
    E_CHECK_EQ_INT(e_cutscene_event(e), DATA_EVENT_GIVE_AMMO);
    E_CHECK_EQ_INT(e_cutscene_event(e), -1);

    /* t = 2: the waiting subtitle stops the clock, however long. */
    E_CHECK(run(e, 3));
    E_CHECK(!e_cutscene_waiting(e));
    E_CHECK(run(e, 1));
    E_CHECK(e_cutscene_waiting(e));
    E_CHECK(run(e, 40));
    E_CHECK(e_cutscene_waiting(e));
    check_camera(e, 35, 3, 20);
    E_REQUIRE(e_cutscene_player(e, &pos, &yaw));
    E_CHECK_NEAR(pos.z / 65536.0, 24 + 4 * 0.5, 0.01); /* walking: 24 -> 28 over 1..3 s */
    /* Held buttons and other buttons do not count. */
    E_CHECK(e_cutscene_step(e, buttons(E_BTN_A, 0), STEP));
    E_CHECK(e_cutscene_step(e, buttons(E_BTN_B | E_BTN_UP, E_BTN_B | E_BTN_UP), STEP));
    E_CHECK(e_cutscene_waiting(e));
    /* A new press resumes: t = 2.25. */
    E_CHECK(e_cutscene_step(e, buttons(E_BTN_A, E_BTN_A), STEP));
    E_CHECK(!e_cutscene_waiting(e));

    /* The camera holds until the cut at t = 3, then jumps. */
    E_CHECK(run(e, 2)); /* 2.75 */
    check_camera(e, 35, 3, 20);
    E_CHECK(run(e, 1)); /* 3 */
    check_camera(e, 27, 4, 22);
    E_CHECK_EQ_INT(e_cutscene_event(e), -1);
    E_CHECK(run(e, 2)); /* 3.5 */
    check_camera(e, 29, 3.5, 20.5);
    E_CHECK_EQ_INT(e_cutscene_event(e), DATA_EVENT_GIVE_AMMO);
    E_CHECK(run(e, 1));  /* 3.75 */
    E_CHECK(!run(e, 1)); /* 4: over */
    E_CHECK(!e_cutscene_running(e));
    check_camera(e, 31, 3, 19);
    E_REQUIRE(e_cutscene_player(e, &pos, &yaw));
    E_CHECK_EQ_INT(pos.x, E_FX(31));
    E_CHECK_EQ_INT(pos.z, E_FX(28));
    E_CHECK_EQ_INT(yaw, E_ANGLE_HALF);
    for (i = 0; i < 3; i++) E_CHECK(!e_cutscene_step(e, NULL, STEP));
}

E_TEST(skipping_makes_every_event_happen)
{
    e_engine *e = start();
    E_REQUIRE(e != NULL);
    E_REQUIRE(e_cutscene_play(e, DATA_CUTSCENE_TALK));
    E_CHECK(!e_cutscene_step(e, buttons(E_BTN_SELECT, E_BTN_SELECT), STEP));
    E_CHECK(!e_cutscene_running(e));
    /* Not replayed over events nobody has taken. */
    E_CHECK(!e_cutscene_play(e, DATA_CUTSCENE_TALK));
    E_CHECK_EQ_INT(e_cutscene_event(e), DATA_EVENT_GIVE_AMMO);
    E_CHECK_EQ_INT(e_cutscene_event(e), DATA_EVENT_GIVE_AMMO);
    E_CHECK_EQ_INT(e_cutscene_event(e), -1);
    E_CHECK(e_cutscene_play(e, DATA_CUTSCENE_TALK));
    /* A huge step stops at the wait, at most one at a time. */
    E_CHECK(e_cutscene_step(e, NULL, E_FX(30000)));
    E_CHECK(e_cutscene_waiting(e));
    E_CHECK_EQ_INT(e_cutscene_event(e), DATA_EVENT_GIVE_AMMO);
    E_CHECK_EQ_INT(e_cutscene_event(e), -1);
    e_cutscene_advance(e);
    E_CHECK(!e_cutscene_step(e, NULL, E_FX(30000)));
    E_CHECK_EQ_INT(e_cutscene_event(e), DATA_EVENT_GIVE_AMMO);
}

/* Paints `s` (ASCII) at (x, y) into img. */
static void ref_ascii(e_color *img, int x, int y, const char *s, e_color c)
{
    const e_font *f = g_game_data.font;
    for (; *s != '\0'; s++, x += f->w) {
        int g, row, col;
        for (g = 0; g < f->nglyphs && f->codes[g] != (unsigned char)*s; g++) {}
        for (row = 0; row < f->h; row++) {
            for (col = 0; col < f->w; col++) {
                if (f->rows[g * f->h + row] & (0x80 >> col)) img[(y + row) * W + x + col] = c;
            }
        }
    }
}

E_TEST(subtitles_sit_in_a_box_at_the_bottom)
{
    static e_color ref[W * H];
    e_engine *e = start();
    int x, y, wrong = 0, k;
    E_REQUIRE(e != NULL);
    E_REQUIRE(e_cutscene_play(e, DATA_CUTSCENE_TALK));
    E_CHECK(run(e, 8)); /* t = 2: speaker, one line, waiting */
    E_REQUIRE(e_cutscene_waiting(e));
    e_render(e, present_band, NULL);
    /* Two lines of 10 px less one, and 4 px of padding: 27 px, 4 from the
     * bottom. */
    for (y = 191; y < 218; y++) {
        for (x = 4; x < 316; x++) ref[y * W + x] = E_SUBTITLE_BG;
    }
    ref_ascii(ref, 8, 195, "Vendeur", E_SUBTITLE_SPEAKER_FG);
    ref_ascii(ref, 8, 205, "Tu cherches quelque chose ?", E_SUBTITLE_FG);
    for (k = 0; k < 3; k++) { /* the waiting mark */
        for (x = 307 + k; x < 312 - k; x++) ref[(211 + k) * W + x] = E_SUBTITLE_FG;
    }
    for (y = 191; y < 218; y++) {
        for (x = 4; x < 316; x++) wrong += g_frame[y * W + x] != ref[y * W + x];
    }
    E_CHECK_EQ_INT(wrong, 0);
    E_CHECK(g_frame[190 * W + 4] != E_SUBTITLE_BG);
}

/* A cutscene written in C: a pedestrian walking on the spot in front of the
 * camera, after a wait at the start. */
static const e_cut_camera hand_camera[] = {
    { 0, { E_FX(31), E_FX(3), E_FX(18) }, { E_FX(31), E_FX(1), E_FX(26) }, E_CUT_LINEAR,
      { 0, 0, 0 } },
};
static const e_cut_pose hand_keys[] = {
    { 0, { E_FX(31), E_FX_FRAC(1, 4), E_FX(23) }, E_ANGLE_HALF, DATA_ANIM_PEDESTRIAN_WALK },
};
static const e_cut_actor hand_actors[] = {
    { hand_keys, 1, DATA_PREFAB_PEDESTRIAN, 0, { 0, 0, 0 } },
};
static const e_cut_subtitle hand_subtitles[] = {
    { 0, 0, NULL, "..." },
};
static const e_cutscene hand = {
    hand_camera, hand_actors, NULL, hand_subtitles, E_FX(2), 1, 1, 0, 1, DATA_SCENE_TEST, 0
};

E_TEST(a_cutscene_written_in_c_draws_its_actors_and_keeps_them_moving_while_it_waits)
{
    static e_color first[W * H], ref[W * H];
    e_engine *e = start();
    e_cutscene bad = hand;
    int y, diff = 0;
    E_REQUIRE(e != NULL);
    bad.scene = DATA_SCENE_TEST_ROOM;
    E_CHECK(!e_cutscene_play_data(e, &bad));
    bad = hand;
    bad.duration = 0;
    E_CHECK(!e_cutscene_play_data(e, &bad));
    bad = hand;
    bad.nactors = E_CUTSCENE_MAX_ACTORS + 1;
    E_CHECK(!e_cutscene_play_data(e, &bad));
    E_CHECK(!e_cutscene_play_data(e, NULL));

    E_REQUIRE(e_cutscene_play_data(e, &hand));
    /* It waits from the first step, the walk not begun. */
    E_CHECK(e_cutscene_step(e, NULL, E_FX_FRAC(1, 8)));
    e_render(e, present_band, NULL);
    memcpy(first, g_frame, sizeof(first));
    /* The same picture as drawing the actor by hand, above the subtitle. */
    e_draw_prefab_anim(e, DATA_PREFAB_PEDESTRIAN,
                       e_v3(E_FX(31), E_FX_FRAC(1, 4), E_FX(23)), E_ANGLE_HALF,
                       DATA_ANIM_PEDESTRIAN_WALK, 0);
    e_render(e, present_band, NULL);
    memcpy(ref, g_frame, sizeof(ref));
    E_CHECK(memcmp(first, ref, sizeof(e_color) * W * 190) == 0);
    /* And not the empty street. */
    e_render(e, present_band, NULL);
    E_CHECK(memcmp(first, g_frame, sizeof(e_color) * W * 190) != 0);
    /* Still waiting, the legs go on. */
    E_CHECK(e_cutscene_step(e, NULL, E_FX_FRAC(1, 5)));
    E_CHECK(e_cutscene_waiting(e));
    e_render(e, present_band, NULL);
    for (y = 0; y < 190 * W; y++) diff += g_frame[y] != first[y];
    E_CHECK(diff > 0);
}

/* ------------------------------------------------------------------------- */
/* The game's side                                                           */
/* ------------------------------------------------------------------------- */

static void frame(e_engine *e, uint32_t held, uint32_t pressed)
{
    e_update(e, buttons(held, pressed), E_FX_FRAC(1, 20));
    e_render(e, present_band, NULL);
}

static int despawnable(e_engine *e)
{
    int i, n = 0;
    for (i = 0; i < G_MAX_CHARACTERS; i++) {
        const e_actor *c = e_actor_get(e, i);
        n += (c->flags & E_ACTOR_ACTIVE) && e_actor_can_despawn(c);
    }
    return n;
}

E_TEST(the_game_freezes_the_world_and_takes_it_back)
{
    e_engine *e = start();
    e_actor *p;
    int i, friend_i;
    e_fx friend_z;
    E_REQUIRE(e != NULL);
    E_CHECK(!g_get_state()->cutscene); /* the test project has no intro */
    for (i = 0; i < 120; i++) frame(e, 0, 0);
    E_CHECK(despawnable(e) > 0);
    friend_i = e_actor_spawn(e, G_ACTOR_PLAYER, E_FX(20), E_FX(24), 0, E_CTRL_SCRIPT, E_ACTOR_PERSISTENT);
    E_REQUIRE(friend_i >= 0);
    e_actor_get(e, friend_i)->intent.move = E_FX_ONE;

    frame(e, E_BTN_START, E_BTN_START); /* debug camera: the cutscene ends it */
    friend_z = e_actor_get(e, friend_i)->body.z;
    E_REQUIRE(g_cutscene_play(e, DATA_CUTSCENE_TALK));
    E_CHECK(!g_get_state()->debug);
    E_CHECK(!g_cutscene_play(e, DATA_CUTSCENE_TALK));
    E_CHECK_EQ_INT(despawnable(e), 0);
    for (i = 0; i < G_MAX_VEHICLES; i++) E_CHECK(!(e_vehicle_get(e, i)->flags & E_VEHICLE_ACTIVE));
    p = g_player();
    /* One second held forward: nobody moves, the buttons of the game are dead
     * and the HUD is gone. */
    for (i = 0; i < 21; i++) frame(e, E_BTN_UP | E_BTN_X, i == 0 ? E_BTN_START : 0);
    E_CHECK_EQ_INT(p->body.z, g_game_data.spawn_pos[2]);
    E_CHECK_EQ_INT(e_actor_get(e, friend_i)->body.z, friend_z);
    E_CHECK(!g_get_state()->debug);
    E_CHECK_EQ_INT(arms_of(p)->ammo[0], 70); /* the first event */
    E_CHECK(g_frame[G_HUD_EDGE * W + G_HUD_EDGE] != G_HUD_BG);
    E_CHECK_EQ_INT(e_get_stats(e)->tris_dropped, 0);

    /* SELECT skips: the same frame goes on without it. */
    frame(e, E_BTN_SELECT, E_BTN_SELECT);
    E_CHECK(!g_get_state()->cutscene);
    E_CHECK_EQ_INT(arms_of(p)->ammo[0], 80);
    /* The ammo put the pistol in the empty hands; SELECT did not go on to the
     * rifle. */
    E_CHECK_EQ_INT(arms_of(p)->weapon, G_WPN_PISTOL);
    E_CHECK_EQ_INT(p->body.x, E_FX(31));
    E_CHECK_EQ_INT(p->body.z, E_FX(28));
    E_CHECK_EQ_INT(p->heading, E_ANGLE_HALF);
    E_CHECK(g_frame[G_HUD_EDGE * W + G_HUD_EDGE] == G_HUD_BG);
    /* Behind the player (it faces south), and the world moves again. */
    E_CHECK(e_engine_camera(e)->pos.z < p->body.z);
    frame(e, 0, 0);
    E_CHECK(e_actor_get(e, friend_i)->body.z != friend_z);
}

E_TEST(the_game_ends_with_the_cutscene)
{
    e_engine *e = start();
    e_actor *p;
    int i, car;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    p = g_player();
    /* From the wheel: the player gets out and its car stays. */
    car = e_vehicle_spawn(e, G_VEHICLE_CAR, E_FX(33), E_FX(24), 0, 0);
    E_REQUIRE(car >= 0);
    frame(e, G_BTN_USE, G_BTN_USE);
    E_REQUIRE(p->flags & E_ACTOR_IN_VEHICLE);
    E_REQUIRE(g_cutscene_play(e, DATA_CUTSCENE_TALK));
    E_CHECK(!(p->flags & E_ACTOR_IN_VEHICLE));
    E_CHECK(e_vehicle_get(e, car)->flags & E_VEHICLE_ACTIVE);
    /* A press every second runs it to its natural end. */
    for (i = 0; i < 200 && g_get_state()->cutscene; i++) {
        uint32_t a = i % 20 == 19 ? E_BTN_A : 0;
        frame(e, a, a);
    }
    E_CHECK(i > 80 && i < 200);
    E_CHECK_EQ_INT(p->body.z, E_FX(28));
    E_CHECK_EQ_INT(arms_of(p)->ammo[0], 80);

    /* Ended from outside the game: it notices at the next update. */
    g_place(e, E_FX(31), E_FX(24), 0);
    E_REQUIRE(g_cutscene_play(e, DATA_CUTSCENE_TALK));
    e_cutscene_skip(e);
    frame(e, 0, 0);
    E_CHECK(!g_get_state()->cutscene);
    E_CHECK_EQ_INT(p->body.z, E_FX(28));
    E_CHECK_EQ_INT(arms_of(p)->ammo[0], 100);

    /* A corpse watches no cutscene. */
    e_actor_kill(e, g_player_index(), -1);
    E_CHECK(!g_cutscene_play(e, DATA_CUTSCENE_TALK));
    e_ai_set_enabled(e, 1);
}
