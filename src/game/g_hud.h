/*
 * g_hud.h - the on-screen information, drawn with the engine's 2D layer
 * (e_draw_text, e_draw_rect).
 *
 *   - The panels (e_ui.h): this module gives them their values (classes.json,
 *     "ui_values") and draws them. What the HUD looks like is in
 *     projects/<game>/ui/hud.ui.json.
 *       health       of the player
 *       weapon       in hand: its number in the pool `weapon`, 0 bare hands;
 *                    -1 in a car
 *       ammo         rounds of the weapon in hand
 *       weapon_name  the text of the weapon in hand, -1: bare hands
 *       weapon_name_1 .. _8, weapon_ammo_1 .. _8   weapon k of the pool: its
 *                    text (-1 when the pool has no weapon k) and the player's
 *                    rounds of it (0: not held). The weapon menu lists them.
 *       objective    a text of the project, -1: none
 *       distance     to its marker in metres, -1 without a marker, -2 without an
 *                    objective
 *       message      the text of the last game_text, -1: none
 *   - Top right, in the debug free camera only: the frame rate and the position
 *     of the camera, drawn here. The frame rate is measured from the dt the
 *     platform gives g_update, so a platform that clamps dt (100 ms on the
 *     calculators) never shows less than 10.
 *
 * File-local names in g_hud.c use the g_hud_ prefix.
 */
#ifndef G_HUD_H
#define G_HUD_H

#include "e_engine.h"

/* The boxes: their distance to the screen edges and the margin around their
 * text, in pixels. */
#define G_HUD_EDGE        2
#define G_HUD_PAD         3
#define G_HUD_FG          E_RGB(255, 255, 255)
#define G_HUD_BG          E_RGB(0, 0, 0)

/* The frame rate shown is the average over windows of this length. */
#define G_HUD_FPS_WINDOW  E_FX_FRAC(1, 2)

/* Longest line the HUD builds, in bytes, terminator included. */
#define G_HUD_LINE        48

/* Restarts the frame rate measure (g_init). */
void g_hud_reset(void);

/* Counts one frame of dt seconds (once per g_update). */
void g_hud_update(e_fx dt);

/* Queues the panels and the debug values for the next frame (once per g_update, after the camera
 * moved). */
void g_hud_draw(e_engine *e);

/* The frame rate of the last full window, in tenths; 0 before the first one
 * (tests). */
int g_hud_fps10(void);

#endif /* G_HUD_H */
