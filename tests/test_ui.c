/*
 * test_ui.c - the user interface (e_ui.h): menus, focus, buttons, overlays and
 * drawing on data written here, then the demo's title, intro and city, which only
 * gamestates put one after the other (dataset `flow`).
 */
#include "e_test.h"
#include "e_engine.h"

#include "flow/data.c"
#include "game_unity.h"
#include "e_logic_internal.h"
#include "e_ui_internal.h"

#define W E_SCREEN_W
#define H E_SCREEN_H
#define NONE E_LOGIC_NONE
#define RED E_RGB(255, 0, 0)
#define GREEN E_RGB(0, 255, 0)
#define BLUE E_RGB(0, 0, 255)
#define WHITE E_RGB(255, 255, 255)

static e_color g_frame[W * H];

static void present(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    memcpy(&g_frame[y * W], pixels, sizeof(e_color) * (size_t)(W * h));
}

static e_color at(int x, int y)
{
    return g_frame[y * W + x];
}

/* ------------------------------------------------------------------------- */
/* The module, on its own data                                               */
/* ------------------------------------------------------------------------- */

/* Panel MENU has three buttons in a column, HUD is an overlay, TOP a menu that
 * does not pause. Every output counts in the value of its entity's SINK. */
enum { PLAYER, MENU_ENT, B0, B1, B2, HUD_ENT, TOP_ENT, SINK, NENTS };
enum { MENU, HUD, TOP };
enum { V_HP, V_SHOW, V_TEXT };

#define ENT(cls_, out, nout, slot_) \
    { { 0, 0, 0 }, 0, NONE, 0, out, slot_, NONE, cls_, E_ENT_NO_SCENE, nout, 0 }
#define ADD(n, output) \
    { n, 0, SINK, NONE, output, E_IN_ADD, E_TO_ENTITY, E_OUTPUT_HAS_PARAM }

static const e_ent c_ents[NENTS] = {
    ENT(E_CLASS_PLAYER, 0, 0, NONE),
    ENT(E_CLASS_UI_PANEL, 0, 3, NONE),
    ENT(E_CLASS_UI_BUTTON, 3, 1, NONE),
    ENT(E_CLASS_UI_BUTTON, 4, 1, NONE),
    ENT(E_CLASS_UI_BUTTON, 5, 2, NONE),
    ENT(E_CLASS_UI_PANEL, 0, 0, NONE),
    ENT(E_CLASS_UI_PANEL, 0, 0, NONE),
    ENT(E_CLASS_MATH_COUNTER, 0, 0, 0)
};
static const e_ent_output c_out[] = {
    ADD(1, E_OUT_ON_SHOW), ADD(10, E_OUT_ON_HIDE), ADD(100, E_OUT_ON_CANCEL),
    ADD(1000, E_OUT_ON_PRESSED), ADD(10000, E_OUT_ON_PRESSED),
    ADD(100000, E_OUT_ON_PRESSED), ADD(1000000, E_OUT_ON_FOCUS)
};
static const int32_t c_keys[] = { 0, 0, 0 };
static const uint16_t c_slots[] = { SINK };
static const e_logic_data c_logic = {
    .ents = c_ents, .outputs = c_out, .keys = c_keys, .slots = c_slots,
    .nents = NENTS, .nslots = 1
};

#define BUTTON(y_, ent_, cond_, up, down) \
    { .text = "b", .x = 10, .y = y_, .w = 40, .h = 12, .color = BLUE, .text_color = WHITE, \
      .focus_color = RED, .focus_text_color = WHITE, .ent = ent_, .kind = E_UI_BUTTON, \
      .flags = E_UI_FILL, .cond = cond_, .cmp = E_GS_EQ, .cond_value = 1, \
      .nav = { up, down, E_UI_NONE, E_UI_NONE } }

static const e_ui_widget c_menu[] = {
    BUTTON(10, B0, E_UI_NONE, E_UI_NONE, 1),
    BUTTON(30, B1, V_SHOW, 0, 2),
    BUTTON(50, B2, E_UI_NONE, 1, E_UI_NONE)
};
static const e_ui_widget c_hud[] = {
    { .x = 300, .y = 100, .w = 100, .h = 10, .color = GREEN, .kind = E_UI_BAR, .max = 100,
      .value = V_HP, .text_color = BLUE, .flags = E_UI_FILL, .cond = E_UI_NONE },
    { .x = 100, .y = 100, .w = 100, .h = 10, .color = GREEN, .kind = E_UI_BAR, .max = 100,
      .value = V_HP, .text_color = BLUE, .flags = E_UI_FILL, .cond = E_UI_NONE },
    { .x = -1, .y = 36, .kind = E_UI_IMAGE, .cond = E_UI_NONE },
    { .x = 100, .y = 100, .w = 100, .h = 5, .kind = E_UI_RECT, .flags = E_UI_DIM,
      .cond = E_UI_NONE },
    { .text = "\001!|\002#", .x = 200, .y = 150, .kind = E_UI_TEXT, .color = RED,
      .text_color = WHITE, .align = E_UI_CENTER, .flags = E_UI_FILL, .cond = E_UI_NONE },
    /* The text the panel was shown with: nothing without one. */
    { .text = "\003", .x = 60, .y = 190, .kind = E_UI_TEXT, .color = RED,
      .text_color = WHITE, .align = E_UI_LEFT, .flags = E_UI_FILL, .cond = E_UI_NONE }
};
/* 3x2: the first row is transparent, RED, GREEN; the second all RED. */
static const uint8_t c_texels[] = { 0, 1, 2, 1, 1, 1 };
static const e_color c_pal[] = { 0, RED, GREEN };
static const e_ui_image c_images[] = { { c_texels, c_pal, 3, 2, 1, { 0, 0, 0 } } };
static const e_ui_panel c_panels[] = {
    { c_menu, MENU_ENT, 0, E_BTN_SELECT, 3, 1, 1, 0, E_UI_BG_DIM, 0 },
    { c_hud, HUD_ENT, 0, 0, 6, 0, 0, 1, 0, 0 },
    { NULL, TOP_ENT, GREEN, 0, 0, 1, 0, 0, E_UI_BG_OPAQUE, 0 }
};
static const uint8_t c_overlays[] = { HUD };
static const e_ui_data c_ui = { c_panels, c_images, c_overlays, 3, 1, 1, 3 };

static const e_class_set *const c_sets[] = { &e_ui_classes };
static const e_logic_config c_cfg = { c_sets, 1, NULL };

/* An engine with the logic and the panels above, and nothing of the demo's. */
static e_engine *core(void)
{
    static e_game_data d;
    static e_logic logic;
    static e_ui ui;
    e_engine *e;
    d = g_game_data;
    d.logic = NULL;
    d.ui = &c_ui;
    e = e_init(&d);
    if (e == NULL) return NULL;
    e_ai_set_enabled(e, 0);
    /* As e_logic_init does, after the heap is sealed. */
    memset(&logic, 0, sizeof(logic));
    logic.cfg = &c_cfg;
    logic.data = &c_logic;
    *e_engine_logic(e) = &logic;
    memset(&ui, 0, sizeof(ui));
    ui.d = &c_ui;
    *e_engine_ui(e) = &ui;
    e_ui_reset(e);
    e_logic_start(e);
    return e;
}

/* What fired since the last call. */
static int fired(e_engine *e)
{
    int32_t *v = e_logic_value(e, SINK);
    int n;
    e_logic_update(e, 0, NULL);
    n = (int)*v;
    *v = 0;
    return n;
}

/* A press: e_ui_update's result, *left what is left of the input. */
static int press(e_engine *e, uint32_t buttons, e_input *left)
{
    e_input in;
    int paused;
    in.held = in.pressed = buttons;
    paused = e_ui_update(e, &in);
    if (left != NULL) *left = in;
    /* Released. */
    in.held = in.pressed = 0;
    (void)e_ui_update(e, &in);
    return paused;
}

E_TEST(a_menu_takes_the_buttons)
{
    e_engine *e = core();
    e_input in;
    E_REQUIRE(e != NULL);
    E_CHECK_EQ_INT(e_ui_menu(e), -1);
    E_CHECK(!press(e, E_BTN_A, &in));
    E_CHECK(in.held == E_BTN_A && in.pressed == E_BTN_A);

    /* Its button opens it, and is not seen by the game. */
    E_CHECK(press(e, E_BTN_SELECT, &in));
    E_CHECK(in.held == 0 && in.pressed == 0);
    E_CHECK(e_ui_menu(e) == MENU && e_ui_shown(e, MENU));
    E_CHECK_EQ_INT(fired(e), 1);
    e_ui_show(e, MENU); /* already there */
    E_CHECK_EQ_INT(fired(e), 0);
    E_CHECK_EQ_INT(e_ui_focus(e), 0);
    (void)press(e, E_BTN_B, NULL);
    E_CHECK_EQ_INT(fired(e), 100);

    /* Press, then hide: the button stays ignored until it is released. */
    in.held = in.pressed = E_BTN_A | E_BTN_UP;
    E_CHECK(e_ui_update(e, &in));
    E_CHECK_EQ_INT(fired(e), 1000);
    e_ui_hide(e, MENU);
    E_CHECK_EQ_INT(fired(e), 10);
    in.held = E_BTN_A | E_BTN_X;
    in.pressed = E_BTN_X;
    E_CHECK(!e_ui_update(e, &in));
    E_CHECK(in.held == E_BTN_X && in.pressed == E_BTN_X);
    in.held = 0;
    in.pressed = 0;
    (void)e_ui_update(e, &in);
    E_CHECK(!press(e, E_BTN_A, &in));
    E_CHECK_EQ_INT(in.pressed, E_BTN_A);
}

E_TEST(the_focus_skips_what_cannot_be_pressed)
{
    e_engine *e = core();
    E_REQUIRE(e != NULL);
    e_ui_show(e, MENU);
    (void)press(e, E_BTN_DOWN, NULL); /* the second one is hidden */
    E_CHECK_EQ_INT(e_ui_focus(e), 2);
    (void)press(e, E_BTN_DOWN, NULL);
    E_CHECK_EQ_INT(e_ui_focus(e), 2);
    E_CHECK_EQ_INT(fired(e), 1 + 1000000);
    e_ui_set(e, V_SHOW, 1);
    (void)press(e, E_BTN_UP, NULL);
    E_CHECK_EQ_INT(e_ui_focus(e), 1);
    (void)press(e, E_BTN_A, NULL);
    E_CHECK_EQ_INT(fired(e), 10000);
    /* The focused one goes: the first takes the focus, or none. */
    e_ui_set(e, V_SHOW, 0);
    E_CHECK_EQ_INT(e_ui_focus(e), 0);
    e_logic_send(e, B0, E_IN_DISABLE, 0, 0);
    (void)fired(e);
    E_CHECK_EQ_INT(e_ui_focus(e), 2);
    e_logic_send(e, B2, E_IN_DISABLE, 0, 0);
    e_logic_send(e, B0, E_IN_PRESS, 0, 0);
    E_CHECK_EQ_INT(fired(e), 0);
    E_CHECK_EQ_INT(e_ui_focus(e), -1);
    (void)press(e, E_BTN_A | E_BTN_DOWN, NULL);
    E_CHECK_EQ_INT(fired(e), 0);
}

E_TEST(menus_are_stacked)
{
    e_engine *e = core();
    E_REQUIRE(e != NULL);
    e_logic_send(e, MENU_ENT, E_IN_SHOW, 0, 0);
    e_logic_send(e, TOP_ENT, E_IN_SHOW, 0, 0);
    (void)fired(e);
    E_CHECK_EQ_INT(e_ui_menu(e), TOP);
    E_CHECK(press(e, E_BTN_A, NULL)); /* the one under it pauses */
    E_CHECK_EQ_INT(fired(e), 0);
    e_logic_send(e, MENU_ENT, E_IN_HIDE, 0, 0); /* from under the other */
    E_CHECK_EQ_INT(fired(e), 10);
    E_CHECK_EQ_INT(e_ui_menu(e), TOP);
    E_CHECK(!press(e, 0, NULL));
    e_ui_hide(e, TOP);
    E_CHECK_EQ_INT(e_ui_menu(e), -1);
    /* A disabled panel is not shown; a new game starts from the first panels. */
    e_logic_send(e, MENU_ENT, E_IN_DISABLE, 0, 0);
    e_logic_send(e, MENU_ENT, E_IN_SHOW, 0, 0);
    E_CHECK_EQ_INT(fired(e), 0);
    E_CHECK(!e_ui_shown(e, MENU));
    e_ui_hide(e, HUD);
    e_ui_set(e, V_HP, 3);
    e_ui_reset(e);
    E_CHECK(e_ui_shown(e, HUD));
    E_CHECK_EQ_INT(e_ui_get(e, V_HP), 0);
}

E_TEST(panels_are_drawn)
{
    e_engine *e = core();
    e_color sky;
    int x, n;
    E_REQUIRE(e != NULL);
    e_ui_set(e, V_HP, 25);
    e_ui_set(e, V_TEXT, DATA_TEXT_HUD_HEALTH);
    e_ui_draw(e);
    e_render(e, present, NULL);
    /* The bar, a quarter full, its upper half darkened; the one that leaves the
     * screen is cut. */
    E_CHECK(at(124, 107) == GREEN && at(125, 107) == BLUE && at(199, 107) == BLUE);
    E_CHECK_EQ_INT(at(124, 102), (GREEN & 0xF7DE) >> 1);
    E_CHECK(at(319, 105) == GREEN);
    /* The image: cut on the left, across two bands, its transparent texel not
     * drawn (it is the one off the screen). */
    E_CHECK(at(0, 36) == RED && at(1, 36) == GREEN);
    E_CHECK(at(0, 37) == RED && at(1, 37) == RED && at(2, 37) != RED);
    /* "25|Vie", 6 glyphs: 36 pixels and 3 around, centred on 200. */
    E_CHECK(at(179, 147) == RED && at(220, 161) == RED);
    E_CHECK(at(178, 147) != RED && at(221, 161) != RED && at(220, 162) != RED);
    for (n = 0, x = 182; x < 218; x++) n += at(x, 153) == WHITE;
    E_CHECK(n > 3);
    sky = at(310, 40);

    /* Under a menu that dims, with its focus; nothing of it is left after. */
    e_ui_show(e, MENU);
    e_ui_draw(e);
    e_render(e, present, NULL);
    E_CHECK(at(11, 11) == RED && at(11, 51) == BLUE && at(11, 31) != BLUE);
    E_CHECK_EQ_INT(at(310, 40), (sky & 0xF7DE) >> 1);

    /* An opaque one hides the overlays, the menus under it and the world. */
    e_ui_show(e, TOP);
    e_ui_draw(e);
    e_render(e, present, NULL);
    for (n = 0, x = 0; x < W * H; x++) n += g_frame[x] != GREEN;
    E_CHECK_EQ_INT(n, 0);
    E_CHECK_EQ_INT(e_get_stats(e)->tris_drawn, 0);

    e_ui_hide(e, TOP);
    e_ui_hide(e, MENU);
    e_ui_draw(e);
    e_render(e, present, NULL);
    E_CHECK_EQ_INT(at(310, 40), sky);
    E_CHECK(e_get_stats(e)->tris_drawn > 0);
}

E_TEST(numbers_and_bars_bear_any_value)
{
    e_engine *e = core();
    E_REQUIRE(e != NULL);
    e_ui_set(e, V_HP, INT32_MIN);
    e_ui_set(e, V_TEXT, -1);
    e_ui_set(e, 3, 5); /* no such value */
    E_CHECK_EQ_INT(e_ui_get(e, 3), 0);
    e_ui_draw(e);
    e_render(e, present, NULL);
    E_CHECK(at(100, 107) == BLUE);
    /* "-2147483648|": 12 glyphs. */
    E_CHECK(at(200 - 36 - 3, 147) == RED && at(200 + 36 + 2, 147) == RED);
    E_CHECK(at(200 - 36 - 4, 147) != RED);
    e_ui_set(e, V_HP, INT32_MAX);
    e_ui_draw(e);
    e_render(e, present, NULL);
    E_CHECK(at(199, 107) == GREEN);
}

/* Show carries a text, which `{@}` writes; a Show to a panel already shown changes
 * only that text. It is kept in a saved game. */
E_TEST(show_gives_a_panel_its_text)
{
    e_engine *e = core();
    e_ui *u;
    uint32_t words[(4 + 2 * E_UI_MAX_PANELS) / 4]; /* 4-byte aligned */
    uint8_t *blob = (uint8_t *)words;
    E_REQUIRE(e != NULL);
    u = *e_engine_ui(e);
    E_CHECK_EQ_INT(u->texts[HUD], -1);
    e_ui_draw(e);
    e_render(e, present, NULL);
    E_CHECK(at(58, 188) != RED);

    /* "Vie", 3 glyphs from x = 60, 3 pixels around. */
    e_logic_send(e, HUD_ENT, E_IN_SHOW, DATA_TEXT_HUD_HEALTH, 0);
    (void)fired(e);
    E_CHECK_EQ_INT(u->texts[HUD], DATA_TEXT_HUD_HEALTH);
    E_CHECK(e_ui_shown(e, HUD));
    e_ui_draw(e);
    e_render(e, present, NULL);
    E_CHECK(at(57, 187) == RED && at(80, 187) == RED && at(81, 187) != RED);

    /* Saved, then forgotten, then loaded back. */
    E_CHECK_EQ_INT((int)e_ui_save_part.size(e), (int)sizeof(words));
    e_ui_save_part.write(e, blob);
    e_logic_send(e, HUD_ENT, E_IN_SHOW, -1, 0);
    (void)fired(e);
    E_CHECK_EQ_INT(u->texts[HUD], -1);
    E_CHECK(e_ui_save_part.read(e, blob, sizeof(words), 1));
    E_CHECK_EQ_INT(u->texts[HUD], DATA_TEXT_HUD_HEALTH);

    /* A number that is no text is none; a damaged save is refused. */
    e_logic_send(e, HUD_ENT, E_IN_SHOW, DATA_TEXT_COUNT, 0);
    (void)fired(e);
    E_CHECK_EQ_INT(u->texts[HUD], -1);
    blob[4] = 0xFF;
    blob[5] = 0x7F;
    E_CHECK(!e_ui_save_part.read(e, blob, sizeof(words), 0));
    e_ui_reset(e);
    E_CHECK_EQ_INT(u->texts[HUD], -1);
}

/* ------------------------------------------------------------------------- */
/* The demo                                                                  */
/* ------------------------------------------------------------------------- */

static void frame(e_engine *e, uint32_t held, uint32_t pressed)
{
    e_input in;
    in.held = held;
    in.pressed = pressed;
    e_update(e, &in, E_FX_FRAC(1, 24));
    e_render(e, present, NULL);
}

/* The title scene, then "play", then the intro in the city, then the game. */
E_TEST(gamestates_go_from_the_title_to_the_city)
{
    e_engine *e = e_init(&g_game_data);
    const e_color title = E_RGB(0x10, 0x18, 0x28);
    int i;
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    frame(e, 0, 0); /* the first frame already */
    E_CHECK_EQ_INT(e_ui_menu(e), DATA_UI_PANEL_TITLE);
    E_CHECK_EQ_INT(e_get_stats(e)->tris_drawn, 0);
    E_CHECK_EQ_INT(at(2, 2), title); /* no HUD */
    for (i = 0; i < 30; i++) frame(e, E_BTN_UP | E_BTN_B, i == 0 ? E_BTN_UP | E_BTN_B : 0);
    E_CHECK_EQ_INT(e_ui_menu(e), DATA_UI_PANEL_TITLE);
    E_CHECK_EQ_INT(e_engine_world(e)->data->scene, DATA_SCENE_TITLE);
    E_CHECK_EQ_INT(g_player()->body.z, g_game_data.spawn_pos[2]);

    /* The frame of the press is the intro's first: the city never shows before. */
    frame(e, E_BTN_A, E_BTN_A);
    E_CHECK_EQ_INT(e_engine_world(e)->data->scene, DATA_SCENE_CITY);
    E_CHECK(g_get_state()->cutscene && e_cutscene_running(e));
    E_CHECK_EQ_INT(e_ui_menu(e), -1);
    for (i = 0; i < 48; i++) frame(e, 0, 0);
    E_CHECK(g_get_state()->cutscene);
    frame(e, E_BTN_SELECT, E_BTN_SELECT);
    frame(e, 0, 0);
    E_CHECK(!g_get_state()->cutscene);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_INTRO_STORY);
    E_CHECK_EQ_INT(e_logic_machine_state(e, 0), DATA_GS_STATE_INTRO_STORY_CITY);
    E_CHECK_EQ_INT(at(2, 2), G_HUD_BG); /* the HUD */
    E_CHECK(e_get_stats(e)->tris_drawn > 0);
    E_CHECK_EQ_INT(e_logic_dropped(e), 0);
    i = g_player()->body.x;
    frame(e, E_BTN_UP, E_BTN_UP);
    E_CHECK(g_player()->body.x != i);
}

E_TEST(select_weapon_only_takes_what_is_held)
{
    e_engine *e = e_init(&g_game_data);
    arm_player();
    E_REQUIRE(e != NULL);
    e_logic_send(e, 0, DATA_IN_SELECT_WEAPON, G_WPN_RIFLE, 0);
    frame(e, 0, 0);
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_RIFLE);
    /* The values of the panels: the weapon in hand and the slots of the pool. */
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_WEAPON_NAME), DATA_TEXT_WEAPON_RIFLE);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_AMMO), G_WPN_START_RIFLE_AMMO);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_WEAPON_NAME_1), DATA_TEXT_WEAPON_PISTOL);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_WEAPON_AMMO_1), G_WPN_START_PISTOL_AMMO);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_WEAPON_NAME_2), DATA_TEXT_WEAPON_RIFLE);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_WEAPON_NAME_3), -1);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_WEAPON_AMMO_8), 0);
    arms_of(g_player())->ammo[G_WPN_PISTOL - 1] = 0;
    e_logic_send(e, 0, DATA_IN_SELECT_WEAPON, G_WPN_PISTOL, 0);
    e_logic_send(e, 0, DATA_IN_SELECT_WEAPON, 99, 0);
    e_logic_send(e, 0, DATA_IN_SELECT_WEAPON, -1, 0);
    frame(e, 0, 0);
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_RIFLE);
    e_logic_send(e, 0, DATA_IN_SELECT_WEAPON, G_WPN_NONE, 0);
    frame(e, 0, 0);
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_NONE);
}

/* The platform's store of a saved game, in RAM (e_save.h). */
static uint8_t s_store[8192];
static int32_t s_len = -1;

int e_platform_save_write(const void *bytes, uint32_t len)
{
    if (len > sizeof(s_store)) return 0;
    memcpy(s_store, bytes, len);
    s_len = (int32_t)len;
    return 1;
}

int32_t e_platform_save_read(void *buf, uint32_t max)
{
    uint32_t n = s_len < 0 ? 0 : ((uint32_t)s_len < max ? (uint32_t)s_len : max);
    if (s_len < 0) return -1;
    memcpy(buf, s_store, n);
    return (int32_t)n;
}

/* "Continuer" shows on the title once a game is saved, and takes it back. */
E_TEST(the_title_continues_a_saved_game)
{
    e_engine *e = e_init(&g_game_data);
    e_fx x, z;
    int i;
    E_REQUIRE(e != NULL);
    s_len = -1;
    e_ai_set_enabled(e, 0);
    frame(e, 0, 0);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_SAVE), 0);
    frame(e, E_BTN_DOWN, E_BTN_DOWN);   /* no other button: the focus stays */
    E_CHECK_EQ_INT(e_ui_focus(e), 3);   /* "play" */
    frame(e, 0, 0);
    frame(e, E_BTN_A, E_BTN_A);
    for (i = 0; i < 48; i++) frame(e, 0, 0);
    frame(e, E_BTN_SELECT, E_BTN_SELECT);   /* the intro is skipped */
    frame(e, 0, 0);
    E_REQUIRE(e_engine_world(e)->data->scene == DATA_SCENE_CITY);
    g_place(e, E_FX(120), E_FX(100), E_ANGLE_DEG(45));
    frame(e, 0, 0);
    x = g_player()->body.x;
    z = g_player()->body.z;
    e_logic_send(e, 0, DATA_IN_SAVE_GAME, 0, 0);
    frame(e, 0, 0);
    E_REQUIRE(s_len > 0);
    printf("  save of the city: %d B\n", (int)s_len);

    /* Another time: the title, with "Continuer". */
    e = e_init(&g_game_data);
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);
    frame(e, 0, 0);
    E_CHECK_EQ_INT(e_engine_world(e)->data->scene, DATA_SCENE_TITLE);
    E_CHECK_EQ_INT(e_ui_menu(e), DATA_UI_PANEL_TITLE);
    E_CHECK_EQ_INT(e_ui_get(e, DATA_UI_VALUE_SAVE), 1);
    frame(e, E_BTN_DOWN, E_BTN_DOWN);
    frame(e, 0, 0);
    E_CHECK_EQ_INT(e_ui_focus(e), 4);   /* "continue" */
    frame(e, E_BTN_A, E_BTN_A);
    frame(e, 0, 0);
    E_CHECK_EQ_INT(e_engine_world(e)->data->scene, DATA_SCENE_CITY);
    E_CHECK_EQ_INT(e_ui_menu(e), -1);
    E_CHECK(e_ui_shown(e, DATA_UI_PANEL_HUD));
    E_CHECK(!g_get_state()->cutscene);
    E_CHECK_EQ_INT(e_logic_machine(e, 0), DATA_GAMESTATE_INTRO_STORY);
    E_CHECK(e_fxabs(g_player()->body.x - x) < E_FX_FRAC(1, 16));
    E_CHECK(e_fxabs(g_player()->body.z - z) < E_FX_FRAC(1, 16));
    E_CHECK_EQ_INT(g_player()->heading, E_ANGLE_DEG(45));
    for (i = 0; i < 10; i++) frame(e, E_BTN_UP, E_BTN_UP);
    E_CHECK(e_fxabs(g_player()->body.x - x) + e_fxabs(g_player()->body.z - z) >
            E_FX_FRAC(1, 4)); /* it plays */
    E_CHECK(at(2, 2) != E_RGB(0x10, 0x18, 0x28)); /* the world, not the title */
    E_CHECK_EQ_INT(e_logic_dropped(e), 0);
}
