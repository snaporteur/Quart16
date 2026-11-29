/*
 * g_hud.c - the on-screen information (g_hud.h). Fixed point only, no libc
 * formatting: the lines are built by hand.
 */
#include "game.h"
#include "data.h"

static struct {
    e_fx     time;     /* seconds in the current window */
    uint16_t frames;   /* frames in the current window */
    uint16_t fps10;    /* last full window, tenths of a frame per second */
} g_hud_s;

/* Appends `s` at p, never past end (which keeps room for the terminator). */
static char *g_hud_put(char *p, const char *end, const char *s)
{
    while (*s != '\0' && p < end) *p++ = *s++;
    *p = '\0';
    return p;
}

static char *g_hud_put_uint(char *p, const char *end, uint32_t v)
{
    char digits[11];
    int n = 10;
    digits[10] = '\0';
    do {
        digits[--n] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    return g_hud_put(p, end, &digits[n]);
}

/* A number given in tenths, as "-12.3". */
static char *g_hud_put_tenths(char *p, const char *end, int32_t v10)
{
    uint32_t mag = v10 < 0 ? 0u - (uint32_t)v10 : (uint32_t)v10;
    char tail[3];
    if (v10 < 0) p = g_hud_put(p, end, "-");
    p = g_hud_put_uint(p, end, mag / 10u);
    tail[0] = '.';
    tail[1] = (char)('0' + mag % 10u);
    tail[2] = '\0';
    return g_hud_put(p, end, tail);
}

/* Metres to tenths of a metre, rounded half away from zero. */
static int32_t g_hud_tenths(e_fx v)
{
    int64_t t = (int64_t)v * 10;
    return (int32_t)((t + (t < 0 ? -(E_FX_ONE / 2) : E_FX_ONE / 2)) / E_FX_ONE);
}

/* A box of `n` lines against the top of the screen, at its left or right
 * edge, as wide as the widest line. */
static void g_hud_box(e_engine *e, char lines[][G_HUD_LINE], int n, int right)
{
    const e_game_data *d = e_engine_world(e)->data;
    int i, w = 0, line_h, x;
    if (d->font == NULL) return;
    line_h = d->font->h + 1;
    for (i = 0; i < n; i++) {
        int lw = e_text_width(d, lines[i]);
        if (lw > w) w = lw;
    }
    w += 2 * G_HUD_PAD;
    x = right ? E_SCREEN_W - G_HUD_EDGE - w : G_HUD_EDGE;
    e_draw_rect(e, x, G_HUD_EDGE, w, n * line_h - 1 + 2 * G_HUD_PAD, G_HUD_BG);
    for (i = 0; i < n; i++) {
        e_draw_text(e, x + G_HUD_PAD, G_HUD_EDGE + G_HUD_PAD + i * line_h, lines[i], G_HUD_FG);
    }
}

/* "Vie 100", and on foot the weapon in hand: "Pistolet 60". */
static void g_hud_player(e_engine *e)
{
    const e_game_data *d = e_engine_world(e)->data;
    const e_actor *p = e_actor_player(e);
    const g_arms *arms = g_weapon_arms(e_actors_player(e));
    char lines[2][G_HUD_LINE];
    char *s;
    int n = 1;

    s = g_hud_put(lines[0], lines[0] + G_HUD_LINE - 1, e_text(d, DATA_TEXT_HUD_HEALTH));
    s = g_hud_put(s, lines[0] + G_HUD_LINE - 1, " ");
    g_hud_put_uint(s, lines[0] + G_HUD_LINE - 1, p->health);

    if (!(p->flags & E_ACTOR_IN_VEHICLE)) {
        const char *end = lines[1] + G_HUD_LINE - 1;
        int id = arms->weapon == G_WPN_PISTOL  ? DATA_TEXT_WEAPON_PISTOL
                 : arms->weapon == G_WPN_RIFLE ? DATA_TEXT_WEAPON_RIFLE
                                               : DATA_TEXT_WEAPON_NONE;
        s = g_hud_put(lines[1], end, e_text(d, id));
        if (arms->weapon == G_WPN_PISTOL || arms->weapon == G_WPN_RIFLE) {
            s = g_hud_put(s, end, " ");
            g_hud_put_uint(s, end, arms->ammo[arms->weapon - 1]);
        }
        n = 2;
    }
    g_hud_box(e, lines, n, 0);
}

/* "FPS 24.0" and "X 128.0 Y 3.5 Z 108.2". */
static void g_hud_debug(e_engine *e)
{
    static const char *const axis[3] = { "X ", " Y ", " Z " };
    const e_game_data *d = e_engine_world(e)->data;
    const e_vec3 pos = e_engine_camera(e)->pos;
    e_fx v[3];
    char lines[2][G_HUD_LINE];
    const char *end = lines[0] + G_HUD_LINE - 1;
    char *s;
    int k;

    s = g_hud_put(lines[0], end, e_text(d, DATA_TEXT_DEBUG_FPS));
    s = g_hud_put(s, end, " ");
    if (g_hud_s.fps10 == 0) {
        g_hud_put(s, end, "-");
    } else {
        g_hud_put_tenths(s, end, g_hud_s.fps10);
    }
    v[0] = pos.x;
    v[1] = pos.y;
    v[2] = pos.z;
    s = lines[1];
    end = lines[1] + G_HUD_LINE - 1;
    for (k = 0; k < 3; k++) {
        s = g_hud_put(s, end, axis[k]);
        s = g_hud_put_tenths(s, end, g_hud_tenths(v[k]));
    }
    g_hud_box(e, lines, 2, 1);
}

void g_hud_reset(void)
{
    g_hud_s.time = 0;
    g_hud_s.frames = 0;
    g_hud_s.fps10 = 0;
}

void g_hud_update(e_fx dt)
{
    if (dt <= 0) return;
    /* A dt this long ends the window by itself, and cannot overflow it. */
    g_hud_s.time += e_fxmin(dt, E_FX(60));
    g_hud_s.frames++;
    if (g_hud_s.time >= G_HUD_FPS_WINDOW || g_hud_s.frames == UINT16_MAX) {
        int64_t f = ((int64_t)g_hud_s.frames * 10 * E_FX_ONE + g_hud_s.time / 2) /
                    g_hud_s.time;
        g_hud_s.fps10 = (uint16_t)(f > UINT16_MAX ? UINT16_MAX : f);
        g_hud_s.time = 0;
        g_hud_s.frames = 0;
    }
}

int g_hud_fps10(void)
{
    return g_hud_s.fps10;
}

/* A line centred in a box, its top at y. */
static void g_hud_line(e_engine *e, const char *text, int y)
{
    const e_game_data *d = e_engine_world(e)->data;
    int w;
    if (text == NULL || d->font == NULL) return;
    w = e_text_width(d, text);
    e_draw_rect(e, (E_SCREEN_W - w) / 2 - G_HUD_PAD, y, w + 2 * G_HUD_PAD,
                d->font->h + 2 * G_HUD_PAD, G_HUD_BG);
    e_draw_text(e, (E_SCREEN_W - w) / 2, y + G_HUD_PAD, text, G_HUD_FG);
}

/* The objective at the bottom, "Rejoins le carrefour 23 m", and the message. */
static void g_hud_logic(e_engine *e)
{
    char line[G_HUD_LINE + 16];
    const char *end = line + sizeof(line) - 1;
    int metres;
    const char *objective = g_logic_objective(e, &metres);
    if (objective != NULL) {
        char *s = g_hud_put(line, end, objective);
        if (metres >= 0) {
            s = g_hud_put(s, end, " ");
            s = g_hud_put_uint(s, end, (uint32_t)metres);
            g_hud_put(s, end, " m");
        }
        g_hud_line(e, line, G_HUD_OBJECTIVE_Y);
    }
    g_hud_line(e, g_logic_message(e), G_HUD_MESSAGE_Y);
}

void g_hud_draw(e_engine *e)
{
    g_hud_player(e);
    g_hud_logic(e);
    if (g_get_state()->debug) g_hud_debug(e);
}
