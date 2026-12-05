/*
 * e_ui.h - the user interface: the panels of the data (assets, *.ui.json), drawn
 * with the 2D layer (docs/ui.md).
 *
 *   Menu     takes the buttons: the arrows move the focus between its buttons, A
 *            presses the focused one, B cancels. Menus are stacked, only the last
 *            one shown reacts, and the game may stand still under them.
 *   Overlay  drawn over the game, which goes on and keeps the buttons.
 *
 * A panel and each of its buttons is an entity of the logic (e_logic.h), in no
 * scene: gamestates and outputs show and hide panels (inputs Show, Hide), and
 * listen to them (OnPressed, OnCancel...). The numbers a panel shows are values
 * the game gives (e_ui_set). Show may carry a text (e_text, often written in
 * the gamestate itself), which the panel's `{@}` writes: subtitles. A Show to
 * a panel already shown changes that text only.
 *
 * Use:
 *     the sets of e_logic_config   &e_ui_classes; e_logic_init then allocates
 *     g_update                     paused = e_ui_update(e, &input);  first
 *                                  ... skip what stands still if paused ...
 *                                  e_ui_set(e, DATA_UI_VALUE_HEALTH, health);
 *                                  e_ui_draw(e);                     last
 * Every function does nothing without panels, or when the set is not registered.
 */
#ifndef E_UI_H
#define E_UI_H

#include "e_logic.h"

/* The buttons of the menus; define them before including this header (or in
 * e_config.h) to change them. */
#ifndef E_UI_BTN_PRESS
#  define E_UI_BTN_PRESS  E_BTN_A
#  define E_UI_BTN_CANCEL E_BTN_B
#endif

/* The classes ui_panel and ui_button. */
extern const e_class_set e_ui_classes;

/*
 * The menus' part of the frame: opens the one whose button was pressed when no
 * menu is shown, else gives the buttons to the last menu. What a menu took is
 * removed from *in, and a button held when the menus go stays removed until it
 * is released. Returns 1 when a menu that pauses the game is shown: the game then
 * calls e_logic_update with dt = 0 and moves nothing.
 */
int e_ui_update(e_engine *e, e_input *in);

/*
 * Queues what is shown for the next e_render: the overlays, then the menus.
 * Under an opaque menu nothing else is drawn, the world included
 * (e_draw_no_world). Call it every frame, last.
 */
void e_ui_draw(e_engine *e);

/* Gives value DATA_UI_VALUE_<NAME>; reads it (0 at first). */
void e_ui_set(e_engine *e, int value, int32_t v);
int32_t e_ui_get(e_engine *e, int value);

/*
 * Shows and hides panel DATA_UI_PANEL_<NAME>, as the inputs Show and Hide do:
 * at once, and OnShow or OnHide fires. Nothing happens when it is already so,
 * when the panel is disabled, or past E_UI_MAX_MENUS menus. A menu shown has its
 * first button focused.
 */
void e_ui_show(e_engine *e, int panel);
void e_ui_hide(e_engine *e, int panel);
int  e_ui_shown(e_engine *e, int panel);

/* The menu that has the buttons, or -1; the widget of it that has the focus, or
 * -1 (no button can have it). */
int e_ui_menu(e_engine *e);
int e_ui_focus(e_engine *e);

/* Back to the panels that are there from the start, every value 0 (a new game). */
void e_ui_reset(e_engine *e);

/* The panels' part of a saved game (e_save.h): the overlays shown and the text
 * of each panel. A loaded game has no menu open. 4 + 2 * E_UI_MAX_PANELS bytes. */
extern const e_save_part e_ui_save_part;

#endif /* E_UI_H */
