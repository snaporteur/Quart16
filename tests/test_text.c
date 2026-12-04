/*
 * test_text.c - the 2D layer (e_text.h) and the game's HUD
 * (g_hud.c), on the small test map and its font.
 *
 * Every drawing is compared pixel by pixel with a reference painted here from
 * the font's bits: positions on and off the screen, band by band, UTF-8
 * decoding, the queue limits, and the HUD's two boxes.
 */
#include "e_test.h"
#include "e_engine.h"
#include "e_text.h"

#include "small/data.c"
#include "game_unity.h"

#include <limits.h>
#include <math.h>
#include <string.h>

#define W E_SCREEN_W
#define H E_SCREEN_H
#define INK   E_RGB(255, 0, 255)
#define PAPER E_RGB(0, 64, 0)

static e_color g_frame[W * H];
static e_color g_ref[W * H];
static e_overlay g_ov;

static void fill(e_color *img, e_color c)
{
    int i;
    for (i = 0; i < W * H; i++) img[i] = c;
}

static int glyph_of(uint32_t c)
{
    const e_font *f = g_game_data.font;
    int i;
    for (i = 0; i < f->nglyphs; i++) {
        if (f->codes[i] == c) return i;
    }
    return -1;
}

/* Paints the code points `s` (0-terminated, '\n' breaks the line) into img. */
static void ref_text(e_color *img, long long x, long long y, const uint32_t *s, e_color c)
{
    const e_font *f = g_game_data.font;
    long long cx = x, cy = y;
    for (; *s != 0; s++) {
        int g, row, col;
        if (*s == '\n') {
            cx = x;
            cy += f->h + 1;
            continue;
        }
        g = glyph_of(*s);
        if (g < 0) g = glyph_of('?');
        for (row = 0; row < f->h; row++) {
            for (col = 0; col < f->w; col++) {
                long long px = cx + col, py = cy + row;
                if ((f->rows[g * f->h + row] & (0x80 >> col)) && px >= 0 && px < W &&
                    py >= 0 && py < H) {
                    img[py * W + px] = c;
                }
            }
        }
        cx += f->w;
    }
}

/* ref_text for an ASCII string. */
static void ref_ascii(e_color *img, int x, int y, const char *s, e_color c)
{
    uint32_t u[128];
    int i;
    for (i = 0; s[i] != '\0' && i < 127; i++) u[i] = (unsigned char)s[i];
    u[i] = 0;
    ref_text(img, x, y, u, c);
}

static void ref_rect(e_color *img, int x, int y, int w, int h, e_color c)
{
    int px, py;
    for (py = y; py < y + h; py++) {
        for (px = x; px < x + w; px++) {
            if (px >= 0 && px < W && py >= 0 && py < H) img[py * W + px] = c;
        }
    }
}

/* Draws the queue over PAPER in one band as tall as the screen. */
static void draw_whole(e_color *img)
{
    static uint16_t depth[1];
    e_band b;
    b.color = img;
    b.depth = depth; /* unused by the 2D layer */
    b.y0 = 0;
    b.h = H;
    b.stride = W;
    fill(img, PAPER);
    e_overlay_draw(&g_ov, g_game_data.font, NULL, &b);
}

static int differences(const e_color *a, const e_color *b)
{
    int i, n = 0;
    for (i = 0; i < W * H; i++) n += a[i] != b[i];
    return n;
}

E_TEST(the_font_has_the_french_letters)
{
    static const uint32_t needed[] = { ' ', '?', 'A', 'z', '0', '~', 0xE9, 0xE0, 0xE7, 0xC9,
                                       0x153, 0xAB, 0xBB, 0x2019, 0x20AC, 0xA0 };
    const e_font *f = g_game_data.font;
    size_t i;
    E_REQUIRE(f != NULL);
    E_CHECK_EQ_INT(f->w, 6);
    E_CHECK_EQ_INT(f->h, 9);
    for (i = 1; i < f->nglyphs; i++) E_CHECK(f->codes[i - 1] < f->codes[i]);
    for (i = 0; i < sizeof(needed) / sizeof(needed[0]); i++) E_CHECK(glyph_of(needed[i]) >= 0);
}

E_TEST(text_is_clipped_at_every_edge)
{
    static const int xs[] = { INT_MIN, -1000, -31, -24, -7, -6, -5, -1, 0, 7, 296, 313, 314,
                              319, 320, INT_MAX };
    static const int ys[] = { INT_MIN, -1000, -20, -19, -10, -9, -8, -1, 0, 100, 212, 213, 214,
                              221, 222, INT_MAX };
    static const uint32_t ref[] = { 'A', 'g', '?', 0xE9, '\n', 'W', 'j', 0 };
    size_t i, j;
    for (i = 0; i < sizeof(xs) / sizeof(xs[0]); i++) {
        for (j = 0; j < sizeof(ys) / sizeof(ys[0]); j++) {
            e_overlay_clear(&g_ov);
            e_overlay_text(&g_ov, g_game_data.font, xs[i], ys[j], "Ag?\xC3\xA9\nWj", INK);
            draw_whole(g_frame);
            fill(g_ref, PAPER);
            ref_text(g_ref, xs[i], ys[j], ref, INK);
            E_CHECK_EQ_INT(differences(g_frame, g_ref), 0);
        }
    }
    E_CHECK_EQ_INT(g_ov.dropped, 0);
}

E_TEST(rectangles_are_clipped)
{
    static const int v[][4] = {
        { 10, 20, 30, 5 },      { -5, -5, 10, 10 },   { 310, 215, 100, 100 },
        { -50, 0, 50, 10 },     { 0, -3, 10, 3 },     { 320, 0, 5, 5 },
        { 0, 222, 5, 5 },       { 5, 5, 0, 5 },       { 5, 5, -3, 5 },
        { INT_MIN, 5, 10, 5 },  { INT_MIN, INT_MIN, INT_MAX, INT_MAX },
        { -10, -10, INT_MAX, INT_MAX },               { INT_MAX, 0, INT_MAX, 5 },
    };
    size_t i;
    for (i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        long long x0 = v[i][0], y0 = v[i][1];
        long long x1 = x0 + v[i][2], y1 = y0 + v[i][3];
        int px, py;
        e_overlay_clear(&g_ov);
        e_overlay_rect(&g_ov, v[i][0], v[i][1], v[i][2], v[i][3], INK);
        draw_whole(g_frame);
        fill(g_ref, PAPER);
        for (py = 0; py < H; py++) {
            for (px = 0; px < W; px++) {
                if (px >= x0 && px < x1 && py >= y0 && py < y1) g_ref[py * W + px] = INK;
            }
        }
        E_CHECK_EQ_INT(differences(g_frame, g_ref), 0);
    }
}

E_TEST(bands_give_the_same_pixels_in_call_order)
{
    static e_color wide[(W + 5) * E_BAND_H];
    static uint16_t depth[1];
    int band, y;
    e_overlay_clear(&g_ov);
    e_overlay_rect(&g_ov, 20, 30, 200, 50, E_RGB(0, 0, 0));
    e_overlay_text(&g_ov, g_game_data.font, 22, 33, "Over the box, across bands", INK);
    e_overlay_text(&g_ov, g_game_data.font, 40, 70, "1\n2\n3\n4\n5\n6\n7\n8", INK);
    e_overlay_rect(&g_ov, 38, 100, 12, 40, PAPER); /* hides the digits under it */
    draw_whole(g_ref);
    for (band = 0; band < E_BAND_COUNT; band++) {
        e_band b;
        int i;
        for (i = 0; i < (W + 5) * E_BAND_H; i++) wide[i] = PAPER;
        b.color = wide;
        b.depth = depth;
        b.y0 = band * E_BAND_H;
        b.h = E_BAND_H;
        b.stride = W + 5;
        e_overlay_draw(&g_ov, g_game_data.font, NULL, &b);
        for (y = 0; y < E_BAND_H; y++) {
            E_CHECK(memcmp(wide + y * (W + 5), g_ref + (b.y0 + y) * W,
                           sizeof(e_color) * W) == 0);
            for (i = W; i < W + 5; i++) E_CHECK(wide[y * (W + 5) + i] == PAPER);
        }
    }
    E_CHECK(g_ref[34 * W + 21] == E_RGB(0, 0, 0));
    E_CHECK(g_ref[101 * W + 40] == PAPER);
}

E_TEST(bad_utf8_and_unknown_characters_show_a_question_mark)
{
    /* A lone continuation byte, a truncated sequence before a letter, an
     * impossible byte, a code point without a glyph, a truncated end. */
    static const char *const s = "\x80\xC3" "A\xFF\xF0\x9F\x98\x80\xE2\x80\x99\xE2\x80";
    static const uint32_t ref[] = { '?', '?', 'A', '?', '?', 0x2019, '?', '?', 0 };
    e_overlay_clear(&g_ov);
    e_overlay_text(&g_ov, g_game_data.font, 4, 4, s, INK);
    draw_whole(g_frame);
    fill(g_ref, PAPER);
    ref_text(g_ref, 4, 4, ref, INK);
    E_CHECK_EQ_INT(differences(g_frame, g_ref), 0);
    E_CHECK_EQ_INT(g_ov.nglyphs, 8);
}

E_TEST(a_full_queue_drops_whole_elements)
{
    char line[51];
    int i;
    memset(line, 'x', 50);
    line[50] = '\0';
    memset(&g_ov, 0, sizeof(g_ov));
    for (i = 0; i < E_MAX_OVERLAY_ITEMS + 3; i++) e_overlay_rect(&g_ov, 0, 0, 1, 1, INK);
    E_CHECK_EQ_INT(g_ov.nitems, E_MAX_OVERLAY_ITEMS);
    E_CHECK_EQ_INT(g_ov.dropped, 3);
    e_overlay_text(&g_ov, g_game_data.font, 0, 0, "no room", INK);
    E_CHECK_EQ_INT(g_ov.dropped, 4);
    E_CHECK_EQ_INT(g_ov.nglyphs, 0);

    e_overlay_clear(&g_ov);
    g_ov.dropped = 0;
    for (i = 0; i < 10; i++) e_overlay_text(&g_ov, g_game_data.font, 0, i * 10, line, INK);
    E_CHECK_EQ_INT(g_ov.nglyphs, 500);
    e_overlay_text(&g_ov, g_game_data.font, 0, 110, line, INK); /* 550 > 512 */
    E_CHECK_EQ_INT(g_ov.nitems, 10);
    E_CHECK_EQ_INT(g_ov.nglyphs, 500);
    E_CHECK_EQ_INT(g_ov.dropped, 1);
    e_overlay_text(&g_ov, g_game_data.font, 0, 120, "abcdefghijkl", INK);
    E_CHECK_EQ_INT(g_ov.nitems, 11);
    E_CHECK_EQ_INT(g_ov.nglyphs, E_MAX_OVERLAY_CHARS);
    /* Nothing to draw takes no room. */
    e_overlay_text(&g_ov, g_game_data.font, 0, 80, "", INK);
    e_overlay_text(&g_ov, g_game_data.font, 0, 80, "\n\n", INK);
    e_overlay_text(&g_ov, NULL, 0, 80, "x", INK);
    e_overlay_text(&g_ov, g_game_data.font, 0, 80, NULL, INK);
    E_CHECK_EQ_INT(g_ov.nitems, 11);
    E_CHECK_EQ_INT(g_ov.dropped, 1);
}

E_TEST(texts_and_widths_come_from_the_data)
{
    static e_game_data bare;
    E_CHECK_EQ_INT(g_game_data.ntexts, DATA_TEXT_COUNT);
    E_CHECK(strcmp(e_text(&g_game_data, DATA_TEXT_HUD_HEALTH), "Vie") == 0);
    E_CHECK(strcmp(e_text(&g_game_data, DATA_TEXT_WEAPON_NONE), "Mains nues") == 0);
    E_CHECK(strcmp(e_text(&g_game_data, -1), "") == 0);
    E_CHECK(strcmp(e_text(&g_game_data, DATA_TEXT_COUNT), "") == 0);
    E_CHECK(g_scene_test_room.font == g_game_data.font);
    E_CHECK(g_scene_test_room.texts == g_game_data.texts);
    E_CHECK_EQ_INT(e_text_width(&g_game_data, "ab\nabc\na"), 18);
    E_CHECK_EQ_INT(e_text_width(&g_game_data, "\xC3\xA9\xE2\x82\xAC"), 12);
    E_CHECK_EQ_INT(e_text_width(&g_game_data, ""), 0);
    bare = g_game_data;
    bare.font = NULL;
    E_CHECK_EQ_INT(e_text_width(&bare, "abc"), 0);
}

static void present_band(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    memcpy(g_frame + (size_t)y * W, pixels, sizeof(e_color) * W * (size_t)h);
}

static e_color *target_band(void *user, int y, int h, int *stride)
{
    (void)user;
    (void)h;
    *stride = W;
    return g_ref + (size_t)y * W;
}

static void present_nothing(void *user, int y, int h, const e_color *pixels)
{
    (void)user;
    (void)y;
    (void)h;
    (void)pixels;
}

E_TEST(the_engine_draws_the_layer_over_the_image_for_one_frame)
{
    static e_color plain[W * H];
    e_engine *e = e_init(&g_game_data);
    E_REQUIRE(e != NULL);
    e_render(e, present_band, NULL);
    memcpy(plain, g_frame, sizeof(plain));

    /* Over the sky (top) and over the ground (bottom). */
    e_draw_rect(e, 60, 4, 30, 8, INK);
    e_draw_text(e, 60, 200, "Salut", INK);
    e_render(e, present_band, NULL);
    memcpy(g_ref, plain, sizeof(plain));
    ref_rect(g_ref, 60, 4, 30, 8, INK);
    ref_ascii(g_ref, 60, 200, "Salut", INK);
    E_CHECK_EQ_INT(differences(g_frame, g_ref), 0);

    /* Not asked again: gone. */
    e_render(e, present_band, NULL);
    E_CHECK_EQ_INT(differences(g_frame, plain), 0);

    /* Drawn into the platform's memory: the same pixels. */
    e_draw_rect(e, 60, 4, 30, 8, INK);
    e_draw_text(e, 60, 200, "Salut", INK);
    e_render_to(e, target_band, present_nothing, NULL);
    memcpy(g_frame, plain, sizeof(plain));
    ref_rect(g_frame, 60, 4, 30, 8, INK);
    ref_ascii(g_frame, 60, 200, "Salut", INK);
    E_CHECK_EQ_INT(differences(g_frame, g_ref), 0);

    /* A scene change drops what was queued. */
    e_draw_rect(e, 0, 0, W, H, INK);
    E_CHECK(e_set_scene(e, &g_scene_test_room));
    e_render(e, present_band, NULL);
    E_CHECK(g_frame[0] != INK);
}

E_TEST(hud_numbers)
{
    char s[G_HUD_LINE] = {0}; /* GCC -Wmaybe-uninitialized reads `end` as an input */
    const char *end = s + G_HUD_LINE - 1;
    g_hud_put_tenths(s, end, 0);
    E_CHECK(strcmp(s, "0.0") == 0);
    g_hud_put_tenths(s, end, -5);
    E_CHECK(strcmp(s, "-0.5") == 0);
    g_hud_put_tenths(s, end, 12345);
    E_CHECK(strcmp(s, "1234.5") == 0);
    g_hud_put_uint(s, end, 4294967295u);
    E_CHECK(strcmp(s, "4294967295") == 0);
    g_hud_put_uint(s, s + 3, 123456u); /* cut, still terminated */
    E_CHECK(strcmp(s, "123") == 0);
    E_CHECK_EQ_INT(g_hud_tenths(E_FX_FRAC(-1, 4)), -3);
    E_CHECK_EQ_INT(g_hud_tenths(E_FX(128) + E_FX_HALF), 1285);
}

E_TEST(hud_frame_rate)
{
    int i;
    g_hud_reset();
    E_CHECK_EQ_INT(g_hud_fps10(), 0);
    g_hud_update(0);
    for (i = 0; i < 9; i++) g_hud_update(E_FX_FRAC(1, 20));
    E_CHECK_EQ_INT(g_hud_fps10(), 0);
    for (i = 0; i < 2; i++) g_hud_update(E_FX_FRAC(1, 20));
    E_CHECK_EQ_INT(g_hud_fps10(), 200);
    for (i = 0; i < 40; i++) g_hud_update(E_FX_FRAC(1, 24));
    E_CHECK_NEAR(g_hud_fps10(), 240, 1);
    g_hud_update(E_FX(30000));
    E_CHECK_EQ_INT(g_hud_fps10(), 0);
}

/* The rows and columns of g_frame that a box of `lines` covers must show them,
 * white on black. */
static void check_box(const char *const *lines, int n, int right)
{
    int i, x, w = 0, h = n * 10 - 1 + 2 * G_HUD_PAD, px, py, wrong = 0;
    for (i = 0; i < n; i++) {
        int lw = 6 * (int)strlen(lines[i]);
        if (lw > w) w = lw;
    }
    w += 2 * G_HUD_PAD;
    x = right ? W - G_HUD_EDGE - w : G_HUD_EDGE;
    ref_rect(g_ref, x, G_HUD_EDGE, w, h, G_HUD_BG);
    for (i = 0; i < n; i++) {
        ref_ascii(g_ref, x + G_HUD_PAD, G_HUD_EDGE + G_HUD_PAD + 10 * i, lines[i], G_HUD_FG);
    }
    for (py = G_HUD_EDGE; py < G_HUD_EDGE + h; py++) {
        for (px = x; px < x + w; px++) wrong += g_frame[py * W + px] != g_ref[py * W + px];
    }
    E_CHECK_EQ_INT(wrong, 0);
    /* The box ends there. */
    E_CHECK(g_frame[(G_HUD_EDGE + h) * W + x] != G_HUD_BG);
}

static void frame(e_engine *e, uint32_t pressed)
{
    e_input in;
    in.held = pressed;
    in.pressed = pressed;
    e_update(e, &in, E_FX_FRAC(1, 20));
    e_render(e, present_band, NULL);
}

E_TEST(hud_shows_the_player_and_the_debug_values)
{
    static const char *const hands[] = { "Vie 100", "Mains nues" };
    static const char *const pistol[] = { "Vie 35", "Pistolet 60" };
    static const char *const driving[] = { "Vie 35" };
    const char *debug[2];
    char pos[64];
    e_vec3 p;
    e_engine *e = e_init(&g_game_data);
    int i;
    arm_player();
    E_REQUIRE(e != NULL);
    e_ai_set_enabled(e, 0);

    frame(e, 0);
    check_box(hands, 2, 0);

    g_player()->health = 35;
    frame(e, G_BTN_NEXT_WEAPON);
    E_CHECK_EQ_INT(arms_of(g_player())->weapon, G_WPN_PISTOL);
    check_box(pistol, 2, 0);

    /* In a car, no weapon line. */
    g_player()->flags |= E_ACTOR_IN_VEHICLE;
    g_player()->vehicle = 0;
    g_hud_draw(e);
    e_render(e, present_band, NULL);
    check_box(driving, 1, 0);
    g_player()->flags &= (uint8_t)~E_ACTOR_IN_VEHICLE;

    /* The debug camera adds the frame rate and the position, top right. */
    for (i = 0; i < 12; i++) frame(e, 0);
    frame(e, E_BTN_START);
    p = e_engine_camera(e)->pos;
    snprintf(pos, sizeof(pos), "X %.1f Y %.1f Z %.1f",
             llround(p.x * 10.0 / 65536.0) / 10.0, llround(p.y * 10.0 / 65536.0) / 10.0,
             llround(p.z * 10.0 / 65536.0) / 10.0);
    debug[0] = "FPS 20.0";
    debug[1] = pos;
    check_box(debug, 2, 1);
    check_box(pistol, 2, 0);
}
