/*
 * test_logic.c - the logic module (e_logic.h): the core on data written here, without
 * any actor or vehicle, then the demo's entities and gamestates on the small
 * test map (assets/gamestates: two missions in a row, with a failure).
 */
#include "e_test.h"
#include "e_engine.h"

#include "small/data.c"
#include "game_unity.h"
#include "e_logic_internal.h"

#include <string.h>

#define DT E_FX_FRAC(1, 4)
#define NONE E_LOGIC_NONE

/* ------------------------------------------------------------------------- */
/* The core, on its own data                                                 */
/* ------------------------------------------------------------------------- */

enum { PLAYER, RELAY, SINK, COUNTER, TIMER, AUTO, LOOP, IN_GROUP, IN_GROUP_SINK, BRANCH, NENTS };

#define ENT(cls_, key, out, nout, slot_, group_, flags_) \
    { { 0, 0, 0 }, 0, NONE, key, out, slot_, group_, cls_, 0, nout, flags_ }

static const e_ent c_ents[NENTS] = {
    { { 0, 0, 0 }, 0, NONE, 0, 0, NONE, NONE, E_CLASS_PLAYER, E_ENT_NO_SCENE, 0, 0 },
    ENT(E_CLASS_LOGIC_RELAY, 0, 0, 3, NONE, NONE, 0),      /* RELAY */
    ENT(E_CLASS_MATH_COUNTER, 0, 3, 0, 0, NONE, 0),        /* SINK: no limit */
    ENT(E_CLASS_MATH_COUNTER, 3, 3, 2, 1, NONE, 0),        /* COUNTER: 0..3 */
    ENT(E_CLASS_LOGIC_TIMER, 6, 5, 2, 2, NONE, 0),         /* TIMER: 1 s, repeats */
    ENT(E_CLASS_LOGIC_AUTO, 0, 7, 1, NONE, NONE, 0),
    ENT(E_CLASS_LOGIC_RELAY, 0, 8, 1, NONE, NONE, 0),      /* LOOP: itself */
    ENT(E_CLASS_LOGIC_RELAY, 0, 9, 2, NONE, 0, E_ENT_START_DISABLED),
    ENT(E_CLASS_MATH_COUNTER, 9, 11, 0, 3, 0, 0),
    ENT(E_CLASS_LOGIC_BRANCH, 12, 11, 2, NONE, NONE, 0)
};
static const int32_t c_keys[] = { 0, 0, 0, 1, 0, 3, E_FX(1), 1, 0, 5, 0, 0, 0 };
static const uint16_t c_slots[] = { SINK, COUNTER, TIMER, IN_GROUP_SINK };
static const e_ent_output c_out[] = {
    /* RELAY: +1 now, +10 in half a second, +100 once */
    { 1, 0, SINK, NONE, E_OUT_ON_TRIGGER, E_IN_ADD, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    { 10, E_FX_HALF, SINK, NONE, E_OUT_ON_TRIGGER, E_IN_ADD, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    { 100, 0, SINK, 0, E_OUT_ON_TRIGGER, E_IN_ADD, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    /* COUNTER: its value goes along; its maximum */
    { 0, 0, SINK, NONE, E_OUT_OUT_VALUE, E_IN_SET_VALUE, E_TO_ENTITY, 0 },
    { 1000, 0, SINK, NONE, E_OUT_ON_HIT_MAX, E_IN_ADD, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    /* TIMER: +1, and the machine */
    { 1, 0, SINK, NONE, E_OUT_ON_TIMER, E_IN_ADD, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    { 0, 0, 0, NONE, E_OUT_ON_TIMER, 0, E_TO_MACHINE, 0 },
    /* AUTO */
    { 7, 0, SINK, NONE, E_OUT_ON_MAP_SPAWN, E_IN_SET_VALUE, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    /* LOOP */
    { 0, 0, LOOP, NONE, E_OUT_ON_TRIGGER, E_IN_TRIGGER, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    /* IN_GROUP: one for outside, one for inside, both late */
    { 1, E_FX(1), SINK, NONE, E_OUT_ON_TRIGGER, E_IN_ADD, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    { 1, E_FX(1), IN_GROUP_SINK, NONE, E_OUT_ON_TRIGGER, E_IN_ADD, E_TO_ENTITY,
      E_OUTPUT_HAS_PARAM },
    /* BRANCH */
    { 1, 0, SINK, NONE, E_OUT_ON_TRUE, E_IN_SET_VALUE, E_TO_ENTITY, E_OUTPUT_HAS_PARAM },
    { 2, 0, SINK, NONE, E_OUT_ON_FALSE, E_IN_SET_VALUE, E_TO_ENTITY, E_OUTPUT_HAS_PARAM }
};
static const e_loadgroup c_groups[] = { { IN_GROUP, 2, 0, 0, 0 } };

/* Machine 0 (root): state 0 --timer--> state 1, which runs machine 1; its result
 * goes back to 0. Machine 1, with the group: state 2 --1 s--> state 3 with a
 * snapshot and v = 5; in state 3, v written: 9 -> restore, 1 -> finish. */
static const uint16_t c_lists[] = { 0 };
static const uint16_t c_roots[] = { 0 };
static const int32_t c_vars[] = { 3 };
static const e_gs_machine c_machines[] = {
    { 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, { 0, 0, 0 } },
    { 2, 0, 0, 0, 0, 2, 2, 0, 1, 1, 1, { 0, 0, 0 } }
};
static const e_gs_state c_states[] = {
    { 0, 0, 0, 0, 0, NONE, 1, 0, 0, 0, 0, { 0, 0, 0 } },
    { 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, { 0, 0, 0 } },
    { 2, 0, 0, 0, 0, NONE, 1, 1, 0, 0, 0, { 0, 0, 0 } },
    { 3, 0, 1, 0, 1, NONE, 2, 0, 1, 0, 1, { 0, 0, 0 } }
};
static const e_gs_rule c_rules[] = {
    { 0, 0, 0, 2, E_GS_ON_OUTPUT, 0, 1, { 0, 0, 0 } },
    { 0, NONE, 0, 3, E_GS_ON_RESULT, 0, 1, { 0, 0, 0 } },
    { E_FX(1), 0, 0, 4, E_GS_AFTER, 0, 3, { 0, 0, 0 } },
    { 0, 0, 0, 7, E_GS_ON_VAR, 1, 1, { 0, 0, 0 } },
    { 0, 0, 1, 8, E_GS_ON_VAR, 1, 2, { 0, 0, 0 } }
};
static const e_gs_cond c_conds[] = { { 9, 0, E_GS_IF_VAR, E_GS_EQ }, { 1, 0, E_GS_IF_VAR, E_GS_EQ } };
static const e_gs_action c_actions[] = {
    { 50, E_FX(9), SINK, E_GS_SEND, E_IN_ADD, E_TO_ENTITY, { 0, 0, 0 } }, /* enter 2: never */
    { 500, 0, SINK, E_GS_SEND, E_IN_ADD, E_TO_ENTITY, { 0, 0, 0 } },      /* exit 3 */
    { 0, 0, 1, E_GS_GOTO, 0, 0, { 0, 0, 0 } },
    { 0, 0, 0, E_GS_GOTO, 0, 0, { 0, 0, 0 } },
    { 5, 0, 0, E_GS_SET, 0, 0, { 0, 0, 0 } },
    { 0, 0, 0, E_GS_SNAPSHOT, 0, 0, { 0, 0, 0 } },
    { 0, 0, 3, E_GS_GOTO, 0, 0, { 0, 0, 0 } },
    { 0, 0, 0, E_GS_RESTORE, 0, 0, { 0, 0, 0 } },
    { 0, 0, 0, E_GS_SET_FLAG, 0, 0, { 0, 0, 0 } },
    { 0, 0, 0, E_GS_FINISH, 0, 0, { 0, 0, 0 } }
};
static const e_gs_datum c_data[] = { { 11, 0, { 0, 0, 0 } }, { 22, 0, { 0, 0, 0 } } };

static const e_logic_data c_logic = {
    c_ents, c_out, c_keys, c_groups, c_machines, c_states, c_rules, c_conds, c_actions, c_data,
    c_lists, c_vars, c_slots, c_roots, NENTS, 1, 2, 1, 4, 1, 1, 1, 1, 0
};

static int c_events[4];
static void c_on_state(e_engine *e, int event, int stack, int machine, int arg)
{
    (void)e; (void)stack; (void)machine; (void)arg;
    c_events[event]++;
}
static const e_logic_config c_config = { NULL, 0, c_on_state };

/* An engine whose logic is the one above, with no set: no actor, no vehicle. */
static e_engine *core(void)
{
    static e_game_data d;
    static e_logic memory;
    e_engine *e;
    e_logic *l = &memory;
    d = g_game_data;
    d.logic = NULL;
    e = e_init(&d);
    e_ai_set_enabled(e, 0);
    /* As e_logic_init does, after the heap is sealed. */
    memset(l, 0, sizeof(*l));
    l->cfg = &c_config;
    l->data = &c_logic;
    *e_engine_logic(e) = l;
    e_engine_world(e)->ents = l->state;
    memset(c_events, 0, sizeof(c_events));
    e_logic_start(e);
    e_logic_update(e, 0, NULL);
    return e;
}

static int32_t value(e_engine *e, int ent)
{
    return *e_logic_value(e, ent);
}

static void frames(e_engine *e, int n)
{
    while (n-- > 0) e_logic_update(e, DT, NULL);
}

E_TEST(outputs_send_inputs_with_delay_and_once)
{
    e_engine *e = core();
    E_CHECK_EQ_INT(value(e, SINK), 7); /* logic_auto */
    e_logic_send(e, SINK, E_IN_SET_VALUE, 0, 0);
    e_logic_send(e, RELAY, E_IN_TRIGGER, 0, 0);
    E_CHECK_EQ_INT(value(e, SINK), 7); /* nothing before the update */
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 101);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 101);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 111);
    e_logic_send(e, RELAY, E_IN_TRIGGER, 0, 0); /* the third line is spent */
    frames(e, 4);
    E_CHECK_EQ_INT(value(e, SINK), 122);
    e_logic_send(e, RELAY, E_IN_DISABLE, 0, 0);
    e_logic_send(e, RELAY, E_IN_TRIGGER, 0, 0);
    frames(e, 4);
    E_CHECK_EQ_INT(value(e, SINK), 122);
    e_logic_send(e, RELAY, E_IN_TOGGLE, 0, 0);
    e_logic_send(e, RELAY, E_IN_KILL, 0, 0);
    e_logic_send(e, RELAY, E_IN_TRIGGER, 0, 0);
    frames(e, 4);
    E_CHECK_EQ_INT(value(e, SINK), 122);
}

E_TEST(a_paused_update_delivers_but_does_not_count_time)
{
    e_engine *e = core();
    int k;
    e_logic_send(e, SINK, E_IN_SET_VALUE, 0, 0);
    e_logic_send(e, RELAY, E_IN_TRIGGER, 0, 0);
    for (k = 0; k < 20; k++) e_logic_update(e, 0, NULL);
    E_CHECK_EQ_INT(value(e, SINK), 101);
}

E_TEST(counters_keep_their_limits_and_pass_their_value)
{
    e_engine *e = core();
    e_logic_send(e, COUNTER, E_IN_ADD, 1, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, COUNTER), 2);
    E_CHECK_EQ_INT(value(e, SINK), 2);
    e_logic_send(e, COUNTER, E_IN_ADD, INT32_MAX, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, COUNTER), 3);
    E_CHECK_EQ_INT(value(e, SINK), 1003);
    e_logic_send(e, COUNTER, E_IN_ADD, 1, 0); /* at the limit already */
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 3);
    e_logic_send(e, COUNTER, E_IN_SUBTRACT, INT32_MIN, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, COUNTER), 3);
}

E_TEST(timers_repeat_and_stop)
{
    e_engine *e = core();
    e_logic_send(e, SINK, E_IN_SET_VALUE, 0, 0);
    e_logic_send(e, TIMER, E_IN_START, E_FX_HALF, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 0);
    frames(e, 2);
    E_CHECK_EQ_INT(value(e, SINK), 1);
    frames(e, 4);
    E_CHECK_EQ_INT(value(e, SINK), 2);
    e_logic_send(e, TIMER, E_IN_STOP, 0, 0);
    frames(e, 8);
    E_CHECK_EQ_INT(value(e, SINK), 2);
}

E_TEST(branches_choose)
{
    e_engine *e = core();
    e_logic_send(e, BRANCH, E_IN_TEST, 0, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 2);
    e_logic_send(e, BRANCH, E_IN_SET_VALUE, 1, 0);
    e_logic_send(e, BRANCH, E_IN_TEST, 0, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 1);
}

E_TEST(a_loop_of_relays_does_not_freeze_the_game)
{
    e_engine *e = core();
    int k;
    e_logic_send(e, LOOP, E_IN_TRIGGER, 0, 0);
    for (k = 0; k < 10; k++) frames(e, 1);
    E_CHECK_EQ_INT(e_logic__get(e)->nqueue, 1);
    /* And it does not starve the others. */
    e_logic_send(e, SINK, E_IN_SET_VALUE, 42, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, SINK), 42);
}

E_TEST(a_full_queue_is_reported)
{
    e_engine *e = core();
    int k;
    for (k = 0; k < E_LOGIC_QUEUE; k++) e_logic_send(e, SINK, E_IN_ADD, 1, E_FX(1));
    E_EXPECT_ASSERT(e_logic_send(e, SINK, E_IN_ADD, 1, E_FX(1)));
    E_CHECK_EQ_INT(e_logic_dropped(e), 1);
}

E_TEST(loadgroups_come_whole_and_take_their_messages_away)
{
    e_engine *e = core();
    E_CHECK(!e_logic_live(e, IN_GROUP));
    e_logic_send(e, IN_GROUP_SINK, E_IN_ADD, 1, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, IN_GROUP_SINK), 5); /* absent: deaf */
    e_logic_load_group(e, 0);
    E_CHECK(e_logic_group_loaded(e, 0));
    E_CHECK(!e_logic_live(e, IN_GROUP)); /* starts disabled */
    e_logic_send(e, IN_GROUP, E_IN_ENABLE, 0, 0);
    e_logic_send(e, IN_GROUP_SINK, E_IN_ADD, 1, 0);
    e_logic_send(e, SINK, E_IN_SET_VALUE, 0, 0);
    e_logic_send(e, IN_GROUP, E_IN_TRIGGER, 0, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, IN_GROUP_SINK), 6);
    e_logic_unload_group(e, 0); /* both late messages are cancelled */
    frames(e, 8);
    E_CHECK_EQ_INT(value(e, SINK), 0);
    E_CHECK_EQ_INT(value(e, IN_GROUP_SINK), 6);
    e_logic_load_group(e, 0); /* as new */
    E_CHECK_EQ_INT(value(e, IN_GROUP_SINK), 5);
    E_CHECK(e_logic_state(e, IN_GROUP) & E_ENTS_DISABLED);
}

/* Sends a write of variable 0 as a rule would. */
static void write_var(e_engine *e, int32_t v)
{
    e_logic *l = e_logic__get(e);
    l->vars[0] = v;
    e_logic__push(l, E_ITEM_VAR, 1, 0, 0, 0, NONE, NONE);
}

E_TEST(gamestates_run_snapshot_restore_and_finish)
{
    e_engine *e = core();
    int32_t v = 0;
    E_CHECK_EQ_INT(e_logic_machine(e, 0), 0);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), 0);
    E_CHECK_EQ_INT(e_logic_machine(e, 1), -1);
    e_logic_send(e, TIMER, E_IN_START, DT, 0);
    frames(e, 2);
    e_logic_send(e, TIMER, E_IN_STOP, 0, 0);
    /* State 1 runs machine 1, which loads its group. */
    E_CHECK_EQ_INT(e_logic_machine(e, 0), 1);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), 2);
    E_CHECK(e_logic_group_loaded(e, 0));
    E_CHECK_EQ_INT(e_logic_var(e, 0), 3);
    E_CHECK(e_logic_state_data(e, 0, 0, &v) && v == 11); /* the machine's */
    frames(e, 4);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), 3);
    E_CHECK(e_logic_state_data(e, 0, 0, &v) && v == 22); /* the state's own */
    E_CHECK_EQ_INT(e_logic_var(e, 0), 5);
    E_CHECK_EQ_INT(c_events[E_GS_EV_SNAPSHOT], 1);
    E_CHECK_EQ_INT(e_logic__get(e)->nqueue, 0); /* state 2's late message is cancelled */

    e_logic_send(e, IN_GROUP_SINK, E_IN_ADD, 1, 0);
    e_logic_send(e, SINK, E_IN_SET_VALUE, 0, 0);
    frames(e, 1);
    E_CHECK_EQ_INT(value(e, IN_GROUP_SINK), 6);
    write_var(e, 9); /* restore: variables and group as they were, no exit action */
    frames(e, 1);
    E_CHECK_EQ_INT(c_events[E_GS_EV_RESTORE], 1);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), 3);
    E_CHECK_EQ_INT(e_logic_var(e, 0), 5);
    E_CHECK_EQ_INT(value(e, IN_GROUP_SINK), 5);
    E_CHECK_EQ_INT(value(e, SINK), 0);

    E_CHECK(!e_logic_result(e, 0) && !e_logic_flag(e, 0));
    write_var(e, 1);
    frames(e, 1);
    E_CHECK(e_logic_result(e, 0) && e_logic_flag(e, 0));
    E_CHECK_EQ_INT(e_logic_machine(e, 0), 0);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), 0);
    E_CHECK(!e_logic_group_loaded(e, 0));
    E_CHECK_EQ_INT(value(e, SINK), 500); /* the exit action */
    frames(e, 60); /* the delayed message of state 2 never comes */
    E_CHECK_EQ_INT(value(e, SINK), 500);
    E_CHECK_EQ_INT(e_logic_dropped(e), 0);
}

/* ------------------------------------------------------------------------- */
/* The demo                                                                  */
/* ------------------------------------------------------------------------- */

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    (void)user; (void)y; (void)h; (void)pixels;
}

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

static void phone(e_engine *e)
{
    g_place(e, E_FX(40), E_FX(62), 0);
    step(e, 0);
    step(e, 1);
    step(e, 0);
}

static e_engine *game(void)
{
    e_engine *e = e_init(&g_game_data);
    e_ai_set_enabled(e, 0);
    steps(e, 2);
    return e;
}

static int crate_blocks(e_engine *e)
{
    return e_world_raycast(e_engine_world(e), e_v3(E_FX(46), E_FX(2), E_FX(24)),
                           e_v3(E_FX(46), E_FX(2), E_FX(32)), NULL);
}

/* The actors of the spawners are told where to go by the entities. */
E_TEST(orders_to_spawned_actors)
{
    e_engine *e = game();
    const int g1 = DATA_ENT_TEST_GUARD_1, g2 = DATA_ENT_TEST_GUARD_2;
    const e_ent *phone_ent = &g_game_data.logic->ents[DATA_ENT_TEST_PHONE];
    const e_actor *a, *p = g_player();
    int k, i;
    phone(e);
    i = e_play_spawned(e, g1);
    E_REQUIRE(i >= 0);
    a = e_actor_get(e, i);
    E_CHECK_EQ_INT(a->ctrl, E_CTRL_NONE);
    e_ai_set_enabled(e, 1);

    e_logic_send(e, g1, E_IN_GO_TO, DATA_ENT_TEST_PHONE, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(a->ctrl, E_CTRL_AI);
    E_CHECK_EQ_INT(e_ai_order_kind(e, i), E_AI_ORDER_GOTO);
    for (k = 0; k < 60 * 30 && e_ai_order_kind(e, i) == E_AI_ORDER_GOTO; k++) step(e, 0);
    printf("  at the phone after %.1f s\n", k / 30.0);
    E_CHECK_EQ_INT(e_ai_order_kind(e, i), E_AI_ORDER_STAY);
    E_CHECK(e_fxabs(a->body.x - phone_ent->pos[0]) < E_FX(2));
    E_CHECK(e_fxabs(a->body.z - phone_ent->pos[2]) < E_FX(2));

    e_logic_send(e, g1, E_IN_FOLLOW, 0, 0);
    g_place(e, E_FX(44), E_FX(62), 0);
    steps(e, 8 * 30);
    E_CHECK(e_fxabs(a->body.x - p->body.x) < E_FX(4));
    E_CHECK(e_fxabs(a->body.z - p->body.z) < E_FX(4));
    e_logic_send(e, g1, E_IN_WANDER, 0, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(e_ai_order_kind(e, i), E_AI_ORDER_WANDER);
    /* The other one was told nothing. */
    E_CHECK_EQ_INT(e_actor_get(e, e_play_spawned(e, g2))->ctrl, E_CTRL_NONE);
    /* Follow something that has no actor: nothing happens. */
    e_logic_send(e, g2, E_IN_FOLLOW, DATA_ENT_TEST_PHONE, 0);
    steps(e, 2);
    E_CHECK_EQ_INT(e_actor_get(e, e_play_spawned(e, g2))->ctrl, E_CTRL_NONE);
}

E_TEST(the_module_is_small)
{
    printf("  e_logic: %u B on the host\n", (unsigned)sizeof(e_logic));
    E_CHECK(sizeof(e_logic) <= 3584);
}

E_TEST(two_missions_in_a_row_with_a_failure)
{
    e_engine *e = game();
    int metres, k;
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_STORY);
    E_CHECK(g_logic_objective(e, &metres) == NULL);
    E_CHECK(!crate_blocks(e));
    E_CHECK_EQ_INT(e_actor_count(e), 1);

    /* Mission 1: its group brings the guards and the crate. */
    phone(e);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_MISSION_01);
    E_CHECK_EQ_INT(e_actor_count(e), 3);
    E_CHECK(crate_blocks(e));
    E_CHECK(strcmp(g_logic_objective(e, &metres), e_text(&g_game_data, DATA_TEXT_OBJ_GUARDS)) == 0);
    E_CHECK(metres > 20 && metres < 32);
    e_actor_kill(e, e_play_spawned(e, DATA_ENT_TEST_GUARD_1), g_player_index());
    steps(e, 2);
    E_CHECK_EQ_INT(e_logic_var(e, DATA_VAR_MISSION_01_KILLS), 1);

    /* The player dies: everything goes away. */
    e_actor_kill(e, g_player_index(), -1);
    steps(e, 2);
    E_CHECK(e_logic_result(e, DATA_RESULT_MISSION_01_FAILED));
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_STORY);
    E_CHECK_EQ_INT(e_actor_count(e), 1);
    E_CHECK(!crate_blocks(e));
    E_CHECK(strcmp(g_logic_message(e), e_text(&g_game_data, DATA_TEXT_MISSION_FAILED)) == 0);
    steps(e, 150); /* respawned, the message is gone */
    E_CHECK(e_actor_alive(g_player()));
    E_CHECK(g_logic_message(e) == NULL);

    /* Again, from the start. */
    phone(e);
    E_CHECK_EQ_INT(e_logic_var(e, DATA_VAR_MISSION_01_KILLS), 0);
    for (k = DATA_ENT_TEST_GUARD_1; k <= DATA_ENT_TEST_GUARD_2; k++) {
        E_REQUIRE(e_play_spawned(e, k) >= 0);
        e_actor_kill(e, e_play_spawned(e, k), g_player_index());
        steps(e, 2);
    }
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), DATA_GS_STATE_MISSION_01_REPORT);
    phone(e);
    E_CHECK(e_logic_result(e, DATA_RESULT_MISSION_01_DONE));
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_STORY);

    /* Mission 2: walk to the goal. Being placed in it is not walking in. */
    phone(e);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_MISSION_02);
    g_place(e, E_FX(31), E_FX(24), 0);
    steps(e, 3);
    E_CHECK(!e_logic_result(e, DATA_RESULT_MISSION_02_DONE));
    g_place(e, E_FX(31), E_FX(28), 0);
    steps(e, 2);
    for (k = 0; k < 60 && !e_logic_flag(e, DATA_FLAG_STORY_DONE); k++) {
        e_input in;
        in.held = E_BTN_UP;
        in.pressed = 0;
        e_update(e, &in, E_FX_FRAC(1, 30));
    }
    E_CHECK(e_logic_flag(e, DATA_FLAG_STORY_DONE));
    phone(e); /* nothing left */
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_STORY);
    E_CHECK_EQ_INT(e_logic_dropped(e), 0);
}

E_TEST(the_deadline_fails_the_mission)
{
    e_engine *e = game();
    int k;
    phone(e);
    for (k = 0; k < 119; k++) e_logic_update(e, E_FX(1), NULL);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_MISSION_01);
    for (k = 0; k < 2; k++) e_logic_update(e, E_FX(1), NULL);
    E_CHECK(e_logic_result(e, DATA_RESULT_MISSION_01_FAILED));
    E_CHECK(!e_logic_group_loaded(e, DATA_GROUP_TEST_MISSION_01));
}

E_TEST(a_full_pool_makes_room_for_a_spawner)
{
    e_engine *e = game();
    int k, first = -1;
    for (k = e_actor_count(e); k < G_MAX_CHARACTERS; k++) {
        int i = e_actor_spawn(e, G_ACTOR_PEDESTRIAN, E_FX(20), E_FX(4 + k), 0, E_CTRL_AI, 0);
        if (first < 0) first = i;
    }
    E_CHECK_EQ_INT(e_actor_count(e), G_MAX_CHARACTERS);
    phone(e);
    E_CHECK(e_play_spawned(e, DATA_ENT_TEST_GUARD_1) >= 0);
    E_CHECK(e_play_spawned(e, DATA_ENT_TEST_GUARD_2) >= 0);
    E_CHECK_EQ_INT(e_actor_count(e), G_MAX_CHARACTERS);
    (void)first;
}

E_TEST(spawners_come_back_with_their_scene)
{
    e_engine *e = game();
    phone(e);
    e_actor_kill(e, e_play_spawned(e, DATA_ENT_TEST_GUARD_1), -1);
    steps(e, 2);
    E_CHECK(g_scene_switch(e, DATA_SCENE_TEST_ROOM, 0));
    steps(e, 3);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_MISSION_01); /* survives */
    E_CHECK_EQ_INT(e_actor_count(e), 1);
    E_CHECK(g_scene_switch(e, DATA_SCENE_TEST, 0));
    steps(e, 3);
    /* The dead one stays dead. */
    E_CHECK_EQ_INT(e_play_spawned(e, DATA_ENT_TEST_GUARD_1), -1);
    E_CHECK(e_play_spawned(e, DATA_ENT_TEST_GUARD_2) >= 0);
    E_CHECK_EQ_INT(e_actor_count(e), 2);
    /* The pool index of another scene's spawner must not answer here. */
    E_CHECK(crate_blocks(e));
}

E_TEST(a_unloaded_group_is_not_drawn)
{
    static uint32_t tris[2];
    e_engine *e = game();
    int k;
    for (k = 0; k < 2; k++) {
        e_engine_camera(e)->pos = e_v3(E_FX(31), E_FX(5), E_FX(32));
        e_camera_look_at(e_engine_camera(e), e_v3(E_FX(46), E_FX(3), E_FX(32)));
        e_render(e, present_band, NULL);
        tris[k] = e_get_stats(e)->instances_drawn;
        e_logic_load_group(e, DATA_GROUP_TEST_MISSION_01);
    }
    E_CHECK_EQ_INT(tris[1], tris[0] + 1);
}
