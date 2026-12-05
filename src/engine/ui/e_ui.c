/*
 * e_ui.c - the panels: which are shown, the focus, and their drawing (e_ui.h).
 */
#include "e_ui_internal.h"
#include "e_memory.h"

#include <string.h>

/* Longest text of a widget once its values are written, in bytes. */
#define UI_TEXT 192

/* Pixels around the text that has a filled rectangle behind it. */
#define UI_PAD 3

E_STATIC_ASSERT(E_UI_MAX_PANELS <= 32, panels_shown_fit_in_a_word);
E_STATIC_ASSERT(E_UI_MAX_WIDGETS < E_UI_NONE, widgets_fit_in_a_byte);

static e_ui *ui_get(e_engine *e)
{
    return *e_engine_ui(e);
}

static int ui_valid(const e_ui *u, int panel)
{
    return u != NULL && panel >= 0 && panel < u->d->npanels;
}

/* ------------------------------------------------------------------------- */
/* Values                                                                    */
/* ------------------------------------------------------------------------- */

void e_ui_set(e_engine *e, int value, int32_t v)
{
    e_ui *u = ui_get(e);
    if (u != NULL && value >= 0 && value < u->d->nvalues) u->values[value] = v;
}

int32_t e_ui_get(e_engine *e, int value)
{
    const e_ui *u = ui_get(e);
    return u != NULL && value >= 0 && value < u->d->nvalues ? u->values[value] : 0;
}

static int ui_visible(const e_ui *u, const e_ui_widget *w)
{
    int32_t v;
    if (w->cond == E_UI_NONE) return 1;
    v = u->values[w->cond];
    switch (w->cmp) {
    case E_GS_EQ: return v == w->cond_value;
    case E_GS_NE: return v != w->cond_value;
    case E_GS_LT: return v < w->cond_value;
    case E_GS_LE: return v <= w->cond_value;
    case E_GS_GT: return v > w->cond_value;
    default:      return v >= w->cond_value;
    }
}

/* ------------------------------------------------------------------------- */
/* Shown, focus                                                              */
/* ------------------------------------------------------------------------- */

/* Whether widget `i` is a button the player can press. */
static int ui_pressable(e_engine *e, const e_ui *u, const e_ui_panel *p, unsigned i)
{
    const e_ui_widget *w = &p->widgets[i];
    return w->kind == E_UI_BUTTON && ui_visible(u, w) && e_logic_live(e, w->ent);
}

/* The focus of menu `k` of the stack, moved to the first button when the one
 * that had it is gone. */
static unsigned ui_focus(e_engine *e, e_ui *u, int k)
{
    const e_ui_panel *p = &u->d->panels[u->menus[k]];
    unsigned i;
    if (u->focus[k] != E_UI_NONE && ui_pressable(e, u, p, u->focus[k])) return u->focus[k];
    for (i = 0; i < p->nwidgets && !ui_pressable(e, u, p, i); i++) {}
    u->focus[k] = (uint8_t)(i < p->nwidgets ? i : E_UI_NONE);
    return u->focus[k];
}

static int ui_stack_index(const e_ui *u, int panel)
{
    int k;
    for (k = 0; k < u->nmenus; k++) {
        if (u->menus[k] == panel) return k;
    }
    return -1;
}

int e_ui_shown(e_engine *e, int panel)
{
    const e_ui *u = ui_get(e);
    if (!ui_valid(u, panel)) return 0;
    if (u->d->panels[panel].menu) return ui_stack_index(u, panel) >= 0;
    return (int)((u->overlays >> panel) & 1u);
}

/* Without any output: the start too. */
static int ui_put(e_ui *u, int panel)
{
    if (!u->d->panels[panel].menu) {
        u->overlays |= (uint32_t)1 << panel;
        return 1;
    }
    if (u->nmenus >= E_UI_MAX_MENUS) return 0;
    u->menus[u->nmenus] = (uint8_t)panel;
    u->focus[u->nmenus++] = E_UI_NONE;
    return 1;
}

void e_ui_show(e_engine *e, int panel)
{
    e_ui *u = ui_get(e);
    const e_ui_panel *p;
    if (!ui_valid(u, panel) || e_ui_shown(e, panel)) return;
    p = &u->d->panels[panel];
    if (e_logic_live(e, p->ent) && ui_put(u, panel)) {
        e_logic_fire(e, p->ent, E_OUT_ON_SHOW, 0, 0);
    }
}

void e_ui_hide(e_engine *e, int panel)
{
    e_ui *u = ui_get(e);
    const e_ui_panel *p;
    int k;
    if (!e_ui_shown(e, panel)) return;
    p = &u->d->panels[panel];
    if (p->menu) {
        u->nmenus--;
        for (k = ui_stack_index(u, panel); k >= 0 && k < u->nmenus; k++) {
            u->menus[k] = u->menus[k + 1];
            u->focus[k] = u->focus[k + 1];
        }
    } else {
        u->overlays &= ~((uint32_t)1 << panel);
    }
    e_logic_fire(e, p->ent, E_OUT_ON_HIDE, 0, 0);
}

int e_ui_menu(e_engine *e)
{
    const e_ui *u = ui_get(e);
    return u != NULL && u->nmenus > 0 ? u->menus[u->nmenus - 1] : -1;
}

int e_ui_focus(e_engine *e)
{
    e_ui *u = ui_get(e);
    unsigned f;
    if (u == NULL || u->nmenus == 0) return -1;
    f = ui_focus(e, u, u->nmenus - 1);
    return f == E_UI_NONE ? -1 : (int)f;
}

void e_ui_reset(e_engine *e)
{
    e_ui *u = ui_get(e);
    const e_ui_data *d;
    int i;
    if (u == NULL) return;
    d = u->d;
    memset(u, 0, sizeof(*u));
    u->d = d;
    for (i = 0; i < E_UI_MAX_PANELS; i++) u->texts[i] = -1;
    for (i = 0; i < d->npanels; i++) {
        if (d->panels[i].shown) (void)ui_put(u, i);
    }
}

#define UI_SAVE_SIZE (4u + 2u * E_UI_MAX_PANELS)

static uint32_t ui_save_size(e_engine *e)
{
    (void)e;
    return UI_SAVE_SIZE;
}

static void ui_save_write(e_engine *e, uint8_t *out)
{
    const e_ui *u = ui_get(e);
    uint32_t overlays = u != NULL ? u->overlays : 0;
    int i;
    memcpy(out, &overlays, 4);
    for (i = 0; i < E_UI_MAX_PANELS; i++) {
        int16_t t = u != NULL ? u->texts[i] : -1;
        memcpy(out + 4 + 2 * i, &t, 2);
    }
}

static int ui_save_read(e_engine *e, const uint8_t *in, uint32_t len, int apply)
{
    e_ui *u = ui_get(e);
    int ntexts = e_engine_world(e)->data->ntexts;
    uint32_t overlays;
    int16_t texts[E_UI_MAX_PANELS];
    int i;
    if (len != UI_SAVE_SIZE) return 0;
    memcpy(&overlays, in, 4);
    memcpy(texts, in + 4, sizeof(texts));
    if (u == NULL) return 1;
    for (i = 0; i < 32; i++) {
        if (((overlays >> i) & 1u) && (i >= u->d->npanels || u->d->panels[i].menu)) return 0;
    }
    for (i = 0; i < E_UI_MAX_PANELS; i++) {
        if (texts[i] < -1 || texts[i] >= ntexts) return 0;
    }
    if (apply) {
        u->overlays = overlays;
        u->nmenus = 0;
        memcpy(u->texts, texts, sizeof(texts));
    }
    return 1;
}

const e_save_part e_ui_save_part = {
    E_SAVE_TAG('U', 'I', 'P', 'N'), ui_save_size, ui_save_write, ui_save_read
};

/* ------------------------------------------------------------------------- */
/* Buttons                                                                   */
/* ------------------------------------------------------------------------- */

/* The focus in a direction, past the buttons that cannot have it. */
static void ui_move(e_engine *e, e_ui *u, int dir)
{
    int k = u->nmenus - 1, n;
    const e_ui_panel *p = &u->d->panels[u->menus[k]];
    unsigned f = ui_focus(e, u, k);
    if (f == E_UI_NONE) return;
    for (n = 0; n < p->nwidgets; n++) {
        f = p->widgets[f].nav[dir];
        if (f == E_UI_NONE) return;
        if (!ui_pressable(e, u, p, f)) continue;
        u->focus[k] = (uint8_t)f;
        e_logic_fire(e, p->widgets[f].ent, E_OUT_ON_FOCUS, 0, 0);
        return;
    }
}

static void ui_buttons(e_engine *e, e_ui *u, uint32_t pressed)
{
    const e_ui_panel *p = &u->d->panels[u->menus[u->nmenus - 1]];
    unsigned f;
    if (pressed & E_BTN_UP) ui_move(e, u, E_UI_UP);
    if (pressed & E_BTN_DOWN) ui_move(e, u, E_UI_DOWN);
    if (pressed & E_BTN_LEFT) ui_move(e, u, E_UI_TOWARDS_LEFT);
    if (pressed & E_BTN_RIGHT) ui_move(e, u, E_UI_TOWARDS_RIGHT);
    f = ui_focus(e, u, u->nmenus - 1);
    if ((pressed & E_UI_BTN_PRESS) && f != E_UI_NONE) {
        e_logic_fire(e, p->widgets[f].ent, E_OUT_ON_PRESSED, 0, 0);
    } else if (pressed & E_UI_BTN_CANCEL) {
        e_logic_fire(e, p->ent, E_OUT_ON_CANCEL, 0, 0);
    }
}

int e_ui_update(e_engine *e, e_input *in)
{
    e_ui *u = ui_get(e);
    int i, pause = 0;
    if (u == NULL) return 0;
    u->swallow &= in->held;
    in->pressed &= ~u->swallow;
    if (u->nmenus > 0) {
        ui_buttons(e, u, in->pressed);
    } else {
        for (i = 0; i < u->d->npanels && u->nmenus == 0; i++) {
            if (u->d->panels[i].open & in->pressed) e_ui_show(e, i);
        }
    }
    if (u->nmenus > 0) {
        u->swallow = in->held;
        in->pressed = 0;
    }
    in->held &= ~u->swallow;
    for (i = 0; i < u->nmenus; i++) pause |= u->d->panels[u->menus[i]].pause;
    return pause;
}

/* ------------------------------------------------------------------------- */
/* Drawing                                                                   */
/* ------------------------------------------------------------------------- */

static char *ui_put_text(char *p, const char *end, const char *s)
{
    while (*s != '\0' && p < end) *p++ = *s++;
    return p;
}

static char *ui_put_int(char *p, const char *end, int32_t v)
{
    char digits[12];
    int n = 11;
    uint32_t mag = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    digits[n] = '\0';
    do {
        digits[--n] = (char)('0' + mag % 10u);
        mag /= 10u;
    } while (mag != 0);
    if (v < 0) digits[--n] = '-';
    return ui_put_text(p, end, &digits[n]);
}

/* `s` with its values and the text of its panel (`shown`) written, in `buf`. */
static void ui_format(e_engine *e, const e_ui *u, const char *s, int shown, char *buf)
{
    const e_game_data *d = e_engine_world(e)->data;
    const char *end = buf + UI_TEXT - 1;
    char *p = buf;
    while (*s != '\0' && p < end) {
        if (*s == E_UI_CODE_SHOWN) {
            p = ui_put_text(p, end, e_text(d, shown));
            s++;
        } else if (*s == E_UI_CODE_VALUE || *s == E_UI_CODE_TEXT) {
            int32_t v = u->values[s[1] - '!'];
            p = *s == E_UI_CODE_VALUE ? ui_put_int(p, end, v)
                                      : ui_put_text(p, end, e_text(d, (int)v));
            s += 2;
        } else {
            *p++ = *s++;
        }
    }
    *p = '\0';
}

static int ui_lines(const char *s)
{
    int n = 1;
    for (; *s != '\0'; s++) n += *s == '\n';
    return n;
}

/* The lines of `buf` (cut in place), each aligned on x. */
static void ui_text(e_engine *e, char *buf, int x, int y, int align, e_color color)
{
    const e_game_data *d = e_engine_world(e)->data;
    char *line = buf;
    for (;;) {
        char *p = line;
        int last, w;
        while (*p != '\0' && *p != '\n') p++;
        last = *p == '\0';
        *p = '\0';
        w = align == E_UI_LEFT ? 0 : e_text_width(d, line);
        e_draw_text(e, x - (align == E_UI_CENTER ? w / 2 : w), y, line, color);
        if (last) return;
        line = p + 1;
        y += d->font->h + 1;
    }
}

/* A colour half as bright. */
static e_color ui_half(e_color c)
{
    return (e_color)((c & 0xF7DEu) >> 1);
}

static void ui_widget(e_engine *e, const e_ui *u, const e_ui_widget *w, int shown, int focused)
{
    const e_game_data *d = e_engine_world(e)->data;
    char buf[UI_TEXT];
    switch (w->kind) {
    case E_UI_RECT:
        if (w->flags & E_UI_DIM) {
            e_draw_dim(e, w->x, w->y, w->w, w->h);
        } else {
            e_draw_rect(e, w->x, w->y, w->w, w->h, w->color);
        }
        break;
    case E_UI_TEXT:
        if (d->font == NULL) break;
        ui_format(e, u, w->text, shown, buf);
        if (buf[0] == '\0') break;
        if (w->flags & E_UI_FILL) {
            int tw = e_text_width(d, buf);
            int x = w->x - (w->align == E_UI_CENTER ? tw / 2 : w->align == E_UI_RIGHT ? tw : 0);
            e_draw_rect(e, x - UI_PAD, w->y - UI_PAD, tw + 2 * UI_PAD,
                        ui_lines(buf) * (d->font->h + 1) - 1 + 2 * UI_PAD, w->color);
        }
        ui_text(e, buf, w->x, w->y, w->align, w->text_color);
        break;
    case E_UI_IMAGE:
        e_draw_image(e, w->x, w->y, w->image);
        break;
    case E_UI_BAR: {
        int32_t v = u->values[w->value];
        int full;
        if (v < 0) v = 0;
        if (v > w->max) v = w->max;
        full = (int)((int64_t)v * w->w / w->max);
        if (w->flags & E_UI_FILL) e_draw_rect(e, w->x, w->y, w->w, w->h, w->text_color);
        e_draw_rect(e, w->x, w->y, full, w->h, w->color);
        break;
    }
    default: {
        e_color ink = focused ? w->focus_text_color : w->text_color;
        if (w->flags & E_UI_FILL) {
            e_draw_rect(e, w->x, w->y, w->w, w->h, focused ? w->focus_color : w->color);
        }
        if (d->font == NULL) break;
        if (!e_logic_live(e, w->ent)) ink = ui_half(ink);
        ui_format(e, u, w->text, shown, buf);
        ui_text(e, buf, w->x + w->w / 2,
                w->y + (w->h - (ui_lines(buf) * (d->font->h + 1) - 1)) / 2, E_UI_CENTER, ink);
        break;
    }
    }
}

static void ui_panel(e_engine *e, const e_ui *u, int panel, unsigned focus)
{
    const e_ui_panel *p = &u->d->panels[panel];
    unsigned i;
    for (i = 0; i < p->nwidgets; i++) {
        if (ui_visible(u, &p->widgets[i])) {
            ui_widget(e, u, &p->widgets[i], u->texts[panel], i == focus);
        }
    }
}

void e_ui_draw(e_engine *e)
{
    e_ui *u = ui_get(e);
    int k, first = -1;
    if (u == NULL) return;
    for (k = 0; k < u->nmenus; k++) {
        if (u->d->panels[u->menus[k]].background == E_UI_BG_OPAQUE) first = k;
    }
    if (first >= 0) {
        e_draw_no_world(e, u->d->panels[u->menus[first]].color);
    } else {
        first = 0;
        for (k = 0; k < u->d->noverlays; k++) {
            int panel = u->d->overlays[k];
            if ((u->overlays >> panel) & 1u) ui_panel(e, u, panel, E_UI_NONE);
        }
    }
    for (k = first; k < u->nmenus; k++) {
        int top = k == u->nmenus - 1;
        if (u->d->panels[u->menus[k]].background == E_UI_BG_DIM) {
            e_draw_dim(e, 0, 0, E_SCREEN_W, E_SCREEN_H);
        }
        ui_panel(e, u, u->menus[k], top ? ui_focus(e, u, k) : E_UI_NONE);
    }
}

/* ------------------------------------------------------------------------- */
/* Classes                                                                   */
/* ------------------------------------------------------------------------- */

static void ui_init(e_engine *e)
{
    const e_ui_data *d = e_engine_world(e)->data->ui;
    e_ui *u;
    if (d == NULL) return;
    E_ASSERT(d->npanels <= E_UI_MAX_PANELS && d->nvalues <= E_UI_MAX_VALUES);
    u = E_ARENA_NEW(e_mem_persistent(), e_ui, 1);
    if (u == NULL) return;
    u->d = d;
    *e_engine_ui(e) = u;
    e_ui_reset(e);
}

static int ui_input(e_engine *e, int ent, const e_ent_msg *m)
{
    e_ui *u = ui_get(e);
    int i, cls = e_logic_get_data(e)->ents[ent].cls;
    if (u == NULL) return 0;
    if (cls == E_CLASS_UI_BUTTON && m->input == E_IN_PRESS) {
        if (e_logic_live(e, ent)) e_logic_fire(e, ent, E_OUT_ON_PRESSED, 0, m->activator);
        return 1;
    }
    if (cls != E_CLASS_UI_PANEL) return 0;
    for (i = 0; i < u->d->npanels && u->d->panels[i].ent != ent; i++) {}
    if (i >= u->d->npanels) return 0;
    if (m->input == E_IN_SHOW) {
        /* Its text first: a panel already shown only changes it. */
        if (e_logic_live(e, ent)) {
            u->texts[i] = (int16_t)(m->param >= 0 && m->param < e_engine_world(e)->data->ntexts
                                        ? m->param
                                        : -1);
        }
        e_ui_show(e, i);
    } else if (m->input == E_IN_HIDE) {
        e_ui_hide(e, i);
    } else {
        return 0;
    }
    return 1;
}

const e_class_set e_ui_classes = { ui_init, ui_input, NULL, NULL };
