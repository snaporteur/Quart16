/*
 * test_character.c - the generic character of g_character.c (task T11) and
 * its use by game.c: one movement for every controller, swapping the player,
 * the pool, persistent characters, one-shot intents.
 *
 * Runs on the small test city (tests/small/data.c) through e_init / e_update
 * / e_render, with the whole game built in by inclusion (game_unity.h), like
 * test_game.c. No test here spawns a car (tests/test_vehicle.c does), and
 * start() turns the AI off (g_ai_set_enabled, T14), so only the controllers
 * of this file move characters (tests/test_ai.c tests the AI).
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"
#include "game_unity.h"

#include <math.h>

#define FX(d) ((e_fx)floor((d) * 65536.0 + 0.5))
#define TO_D(x) ((double)(x) / 65536.0)

#define DT E_FX_FRAC(1, 30)
#define FPS 30

#define YAW_EAST  E_ANGLE_3QUARTER

static uint32_t g_prev_held;

static void present_none(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    (void)y;
    (void)h;
    (void)pixels;
}

/* One frame with `held` as the player's buttons (pressed derived from the
 * previous frame), rendered. */
static void frame(e_engine *e, uint32_t held)
{
    e_input in;
    in.held = held;
    in.pressed = held & ~g_prev_held;
    g_prev_held = held;
    e_update(e, &in, DT);
    e_render(e, present_none, NULL);
}

static void run(e_engine *e, uint32_t held, int frames)
{
    int i;
    for (i = 0; i < frames; i++) frame(e, held);
}

static e_engine *start(void)
{
    g_prev_held = 0;
    g_ai_set_enabled(0);
    return e_init(&g_game_data);
}

static g_intent intent(e_fx move, e_fx turn, unsigned buttons)
{
    g_intent it;
    memset(&it, 0, sizeof(it));
    it.move = move;
    it.turn = turn;
    it.buttons = (uint8_t)buttons;
    return it;
}

/* 1 when two characters are in exactly the same physical state. */
static int same_state(const g_character *a, const g_character *b)
{
    return a->body.x == b->body.x && a->body.y == b->body.y && a->body.z == b->body.z &&
           a->body.vy == b->body.vy && a->body.on_ground == b->body.on_ground &&
           a->heading == b->heading && a->speed == b->speed;
}

static int spawn_at_spawn(e_engine *e, uint8_t ctrl, uint8_t flags)
{
    return g_character_spawn(e, g_game_data.spawn_pos[0], g_game_data.spawn_pos[2],
                             g_game_data.spawn_yaw, ctrl, flags);
}

/* ------------------------------------------------------------------------- */

E_TEST(init_makes_the_player_a_pooled_character)
{
    e_engine *e = start();
    const g_state *s = g_get_state();
    const g_character *p;
    E_REQUIRE(e != NULL);
    p = g_player();
    E_REQUIRE(p != NULL);

    E_CHECK_EQ_INT(s->player, 0);
    E_CHECK_EQ_INT(g_character_count(), 1);
    E_CHECK(p == g_character_get(s->player));
    E_CHECK_EQ_INT(g_character_index(p), 0);
    E_CHECK_EQ_INT(p->flags, G_CHAR_ACTIVE | G_CHAR_PERSISTENT);
    E_CHECK_EQ_INT(p->ctrl, G_CTRL_PLAYER);
    E_CHECK_EQ_INT(p->default_ctrl, G_CTRL_NONE);
    E_CHECK_EQ_INT(p->vehicle, -1);
    E_CHECK_EQ_INT(p->prefab, DATA_PREFAB_PLAYER);
    E_CHECK_EQ_INT(p->body.x, g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(p->body.z, g_game_data.spawn_pos[2]);
    E_CHECK_EQ_INT(p->heading, g_game_data.spawn_yaw);
    E_CHECK(g_character_get(-1) == NULL && g_character_get(G_MAX_CHARACTERS) == NULL);

    /* The game starts with no car, and no brain spawns anyone. */
    E_CHECK_EQ_INT(g_vehicle_count(), 0);
    run(e, G_BTN_USE, 1);   /* "use" with no car around: still on foot */
    run(e, 0, 2 * FPS);
    E_CHECK(!(p->flags & G_CHAR_IN_VEHICLE));
    E_CHECK_EQ_INT(g_character_count(), 1);
}

/* The player (input) and a scripted character (hand-written intents) on the
 * same spot, with the same commands, stay bit-identical: one movement code
 * for every controller. Characters do not collide with each other. */
E_TEST(same_intent_same_motion)
{
    static const struct { uint32_t held; int frames; } script[] = {
        { E_BTN_UP, 20 },
        { E_BTN_UP | E_BTN_LEFT, 10 },
        { E_BTN_UP | E_BTN_A, 15 },
        { E_BTN_UP | E_BTN_A | E_BTN_B, 1 },  /* running jump */
        { E_BTN_UP | E_BTN_A, 25 },
        { E_BTN_RIGHT, 8 },
        { E_BTN_DOWN, 20 },
        { 0, 15 },
    };
    e_engine *e = start();
    g_character *p, *b;
    int ib, ok = 1, moved;
    unsigned k;
    E_REQUIRE(e != NULL);
    p = g_player();
    ib = spawn_at_spawn(e, G_CTRL_SCRIPT, 0);
    E_REQUIRE(ib == 1);
    b = g_character_get(ib);
    E_CHECK(same_state(p, b));

    for (k = 0; k < E_ARRAY_COUNT(script); k++) {
        uint32_t held = script[k].held;
        int i;
        for (i = 0; i < script[k].frames; i++) {
            unsigned buttons = 0;
            e_fx move = 0, turn = 0;
            if (held & E_BTN_UP) move += E_FX_ONE;
            if (held & E_BTN_DOWN) move -= E_FX_ONE;
            if (held & E_BTN_LEFT) turn += E_FX_ONE;
            if (held & E_BTN_RIGHT) turn -= E_FX_ONE;
            if (held & E_BTN_A) buttons |= G_INTENT_RUN;
            if ((held & E_BTN_B) && !(g_prev_held & E_BTN_B)) buttons |= G_INTENT_JUMP;
            b->intent = intent(move, turn, buttons);
            frame(e, held);
            ok &= same_state(p, b);
        }
    }
    E_CHECK(ok);
    moved = abs(p->body.x - g_game_data.spawn_pos[0]) + abs(p->body.z - g_game_data.spawn_pos[2]);
    E_CHECK(moved > E_FX(5));
    E_CHECK(p->body.on_ground && b->body.on_ground);

    /* g_character_step itself, outside game.c, on two characters. */
    {
        g_intent it = intent(E_FX_ONE, E_FX_FRAC(1, 2), G_INTENT_RUN);
        int i;
        g_character_place(e, p, FX(31), FX(24), YAW_EAST);
        g_character_place(e, b, FX(31), FX(24), YAW_EAST);
        for (i = 0; i < FPS; i++) {
            g_character_step(e, p, &it, DT);
            g_character_step(e, b, &it, DT);
        }
        E_CHECK(same_state(p, b));
        E_CHECK(p->speed > G_WALK_SPEED);  /* running */
        /* Half a turn input: 90 deg/s for 1 s. */
        E_CHECK(abs((int16_t)(e_angle)(p->heading - (e_angle)(YAW_EAST + E_ANGLE_QUARTER))) <
                E_ANGLE_DEG(2));
    }
}

/* move and turn beyond -1..1 are clamped. */
E_TEST(intent_is_clamped)
{
    e_engine *e = start();
    g_character *a, *b;
    g_intent big = intent(E_FX(3), -E_FX(5), 0);
    g_intent one = intent(E_FX_ONE, -E_FX_ONE, 0);
    int i;
    E_REQUIRE(e != NULL);
    a = g_character_get(spawn_at_spawn(e, G_CTRL_SCRIPT, 0));
    b = g_character_get(spawn_at_spawn(e, G_CTRL_SCRIPT, 0));
    E_REQUIRE(a != NULL && b != NULL);
    for (i = 0; i < FPS / 2; i++) {
        g_character_step(e, a, &big, DT);
        g_character_step(e, b, &one, DT);
    }
    E_CHECK(same_state(a, b));
    E_CHECK_EQ_INT(a->speed, G_WALK_SPEED);
}

/* JUMP and USE act once and are cleared by game.c; RUN and the axes hold. */
E_TEST(one_shot_bits_are_consumed)
{
    e_engine *e = start();
    g_character *c;
    E_REQUIRE(e != NULL);
    c = g_character_get(spawn_at_spawn(e, G_CTRL_SCRIPT, 0));
    E_REQUIRE(c != NULL);
    run(e, 0, 2);

    c->intent = intent(E_FX_ONE, 0, G_INTENT_RUN | G_INTENT_JUMP | G_INTENT_USE);
    run(e, 0, 1);
    E_CHECK(!c->body.on_ground && c->body.vy > 0);
    E_CHECK_EQ_INT(c->intent.buttons, G_INTENT_RUN);
    E_CHECK_EQ_INT(c->intent.move, E_FX_ONE);
    run(e, 0, 2 * FPS);
    E_CHECK(c->body.on_ground);  /* landed, and did not jump again */
    E_CHECK_EQ_INT(c->speed, e_fxmul(G_WALK_SPEED, G_RUN_FACTOR));
}

/* g_set_player hands the controls to another character; the previous one
 * returns to its own controller and no longer follows the input. */
E_TEST(set_player_moves_the_controls)
{
    e_engine *e = start();
    const g_state *s = g_get_state();
    const e_camera *cam;
    g_character *a, *b, *c;
    e_fx ax, az, bx, bz;
    int ib, ic;
    E_REQUIRE(e != NULL);
    cam = e_engine_camera(e);
    a = g_player();

    /* B on the road, facing east (the curb is at x 36). */
    ib = g_character_spawn(e, FX(31), FX(24), YAW_EAST, G_CTRL_NONE, 0);
    ic = spawn_at_spawn(e, G_CTRL_PEDESTRIAN, 0);
    E_REQUIRE(ib >= 0 && ic >= 0);
    b = g_character_get(ib);
    c = g_character_get(ic);
    E_CHECK_EQ_INT(c->ctrl, G_CTRL_PEDESTRIAN);

    /* Invalid or free slots change nothing. */
    E_CHECK_EQ_INT(g_set_player(-1), 0);
    E_CHECK_EQ_INT(g_set_player(G_MAX_CHARACTERS), 0);
    E_CHECK_EQ_INT(g_set_player(G_MAX_CHARACTERS - 1), 0);
    E_CHECK_EQ_INT(s->player, 0);

    run(e, E_BTN_UP, 5);   /* A walking when the controls leave it */
    E_CHECK_EQ_INT(g_set_player(ib), 1);
    E_CHECK_EQ_INT(s->player, ib);
    E_CHECK(g_player() == b);
    E_CHECK_EQ_INT(b->ctrl, G_CTRL_PLAYER);
    E_CHECK_EQ_INT(a->ctrl, G_CTRL_NONE);
    E_CHECK_EQ_INT(a->intent.move, 0);
    E_CHECK(g_character_can_despawn(b) == 0);

    run(e, 0, FPS / 2);    /* A slows down to a stop: its intent is zero */
    E_CHECK_EQ_INT(a->speed, 0);
    ax = a->body.x;
    az = a->body.z;
    bx = b->body.x;
    bz = b->body.z;

    /* The input now walks B east for 1 s; A does not move at all. */
    run(e, E_BTN_UP, FPS);
    E_CHECK_EQ_INT(a->body.x, ax);
    E_CHECK_EQ_INT(a->body.z, az);
    E_CHECK_NEAR(TO_D(b->body.x - bx), 4.0 - 4.0 * 4.0 / 24 / 2, 0.15);
    E_CHECK_NEAR(TO_D(b->body.z), TO_D(bz), 0.01);
    /* The camera cut to B and follows it, from the west (behind). */
    E_CHECK(cam->pos.x < b->body.x - E_FX(2));
    E_CHECK_NEAR(TO_D(cam->pos.z), TO_D(b->body.z), 0.5);
    E_CHECK(abs((int16_t)(e_angle)(cam->yaw - b->heading)) < E_ANGLE_DEG(3));

    /* To C: B goes back to G_CTRL_NONE, C keeps its own default. */
    E_CHECK_EQ_INT(g_set_player(ic), 1);
    E_CHECK_EQ_INT(b->ctrl, G_CTRL_NONE);
    E_CHECK_EQ_INT(c->ctrl, G_CTRL_PLAYER);
    E_CHECK_EQ_INT(c->default_ctrl, G_CTRL_PEDESTRIAN);
    E_CHECK_EQ_INT(g_set_player(0), 1);
    E_CHECK_EQ_INT(c->ctrl, G_CTRL_PEDESTRIAN);
    E_CHECK_EQ_INT(a->ctrl, G_CTRL_PLAYER);

    /* Back on A: it walks again, B stays. */
    run(e, 0, FPS / 2);
    bx = b->body.x;
    ax = a->body.x;
    az = a->body.z;
    run(e, E_BTN_UP, FPS / 2);
    E_CHECK_EQ_INT(b->body.x, bx);
    E_CHECK(abs(a->body.x - ax) + abs(a->body.z - az) > E_FX(1));

    /* SELECT (debug mode) respawns the player, whoever it is. */
    E_CHECK_EQ_INT(g_set_player(ib), 1);
    run(e, E_BTN_START, 1);   /* SELECT respawns in debug mode (M6) */
    run(e, E_BTN_SELECT, 1);
    run(e, E_BTN_START, 1);
    E_CHECK_EQ_INT(b->body.x, g_game_data.spawn_pos[0]);
    E_CHECK_EQ_INT(b->body.z, g_game_data.spawn_pos[2]);
}

E_TEST(pool_full_and_remove)
{
    e_engine *e = start();
    const e_stats *st;
    uint32_t one;
    int i, idx;
    E_REQUIRE(e != NULL);
    st = e_get_stats(e);

    run(e, 0, 1);
    one = st->instances_drawn;

    /* 11 more fill the pool (the player is slot 0), the 13th fails. */
    for (i = 1; i < G_MAX_CHARACTERS; i++) {
        E_CHECK_EQ_INT(spawn_at_spawn(e, G_CTRL_NONE, 0), i);
    }
    E_CHECK_EQ_INT(g_character_count(), G_MAX_CHARACTERS);
    E_CHECK_EQ_INT(spawn_at_spawn(e, G_CTRL_NONE, 0), -1);

    /* All of them stand on the player's spot, in view: 11 more limbed
     * characters of G_CHAR_PARTS parts each, nothing dropped (E_MAX_DYNAMIC
     * holds them). */
    run(e, 0, 1);
    E_CHECK_EQ_INT(st->instances_drawn, one + (G_MAX_CHARACTERS - 1) * G_CHAR_PARTS);
    E_CHECK_EQ_INT(st->tris_dropped, 0);

    /* A character in a car is not drawn on foot (nor stepped). */
    g_character_get(3)->flags |= G_CHAR_IN_VEHICLE;
    run(e, 0, 1);
    E_CHECK_EQ_INT(st->instances_drawn, one + (G_MAX_CHARACTERS - 2) * G_CHAR_PARTS);
    g_character_get(3)->flags &= (uint8_t)~G_CHAR_IN_VEHICLE;

    /* Remove: the player cannot be, invalid or free slots return 0. */
    E_CHECK_EQ_INT(g_character_remove(0), 0);
    E_CHECK_EQ_INT(g_character_remove(-1), 0);
    E_CHECK_EQ_INT(g_character_remove(G_MAX_CHARACTERS), 0);
    E_CHECK_EQ_INT(g_character_remove(5), 1);
    E_CHECK_EQ_INT(g_character_remove(5), 0);
    E_CHECK_EQ_INT(g_character_get(5)->flags, 0);
    E_CHECK_EQ_INT(g_character_count(), G_MAX_CHARACTERS - 1);
    run(e, 0, 1);
    E_CHECK_EQ_INT(st->instances_drawn, one + (G_MAX_CHARACTERS - 2) * G_CHAR_PARTS);

    /* The free slot is reused, clean. */
    idx = g_character_spawn(e, FX(31), FX(24), YAW_EAST, G_CTRL_SCRIPT, 0);
    E_CHECK_EQ_INT(idx, 5);
    E_CHECK_EQ_INT(g_character_get(5)->ctrl, G_CTRL_SCRIPT);
    E_CHECK_EQ_INT(g_character_get(5)->intent.move, 0);
    E_CHECK_EQ_INT(g_character_get(5)->vehicle, -1);
    E_CHECK_EQ_INT(spawn_at_spawn(e, G_CTRL_NONE, 0), -1);

    /* The pool is emptied by a new e_init, apart from the new player. */
    e = start();
    E_REQUIRE(e != NULL);
    E_CHECK_EQ_INT(g_character_count(), 1);

    printf("  RAM: g_character %u B x %d = %u B, g_vehicle %u B x %d = %u B, g_state %u B\n",
           (unsigned)sizeof(g_character), G_MAX_CHARACTERS,
           (unsigned)(sizeof(g_character) * G_MAX_CHARACTERS), (unsigned)sizeof(g_vehicle),
           G_MAX_VEHICLES, (unsigned)(sizeof(g_vehicle) * G_MAX_VEHICLES),
           (unsigned)sizeof(g_state));
}

/* G_CHAR_PERSISTENT keeps a character from the spawner, not from scripts. */
E_TEST(persistent_character)
{
    e_engine *e = start();
    g_character *pc, *nc;
    int ip, in_;
    E_REQUIRE(e != NULL);

    ip = g_character_spawn(e, FX(31), FX(24), YAW_EAST, G_CTRL_SCRIPT, G_CHAR_PERSISTENT);
    in_ = g_character_spawn(e, FX(31), FX(26), YAW_EAST, G_CTRL_PEDESTRIAN, 0);
    E_REQUIRE(ip >= 0 && in_ >= 0);
    pc = g_character_get(ip);
    nc = g_character_get(in_);
    E_CHECK_EQ_INT(pc->flags, G_CHAR_ACTIVE | G_CHAR_PERSISTENT);
    E_CHECK_EQ_INT(g_character_can_despawn(pc), 0);
    E_CHECK_EQ_INT(g_character_can_despawn(nc), 1);
    E_CHECK_EQ_INT(g_character_can_despawn(g_player()), 0);  /* persistent, and the player */

    /* The player walks away for 10 s: both are still there (the spawner is
     * a stub, but the flags are what T14's spawner reads). */
    run(e, E_BTN_UP | E_BTN_LEFT, 10 * FPS);
    E_CHECK(pc->flags & G_CHAR_ACTIVE);
    E_CHECK(nc->flags & G_CHAR_ACTIVE);

    /* Played, even a non-persistent character cannot be despawned. */
    E_CHECK_EQ_INT(g_set_player(in_), 1);
    E_CHECK_EQ_INT(g_character_can_despawn(nc), 0);
    E_CHECK_EQ_INT(g_character_remove(in_), 0);
    E_CHECK_EQ_INT(g_set_player(0), 1);
    E_CHECK_EQ_INT(g_character_can_despawn(nc), 1);

    /* A script may still remove a persistent character. */
    E_CHECK_EQ_INT(g_character_remove(ip), 1);
    E_CHECK(!(pc->flags & G_CHAR_ACTIVE));
    E_CHECK_EQ_INT(g_character_can_despawn(pc), 0);
}
