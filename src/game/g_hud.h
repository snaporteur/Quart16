/*
 * g_hud.h - the on-screen information, drawn with the engine's 2D layer
 * (e_draw_text, e_draw_rect).
 *
 *   - Top left, always: the player's health and, on foot, the weapon in hand
 *     with its rounds.
 *   - Top right, in the debug free camera only: the frame rate and the position
 *     of the camera.
 *
 * The words come from the project's `texts` (assets/project.json,
 * DATA_TEXT_*); change them there. The frame rate is measured from the dt the
 * platform gives g_update, so a platform that clamps dt (100 ms on the
 * calculators) never shows less than 10.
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
/* Tops of the objective's line and of the message's (g_logic.h). */
#define G_HUD_OBJECTIVE_Y 202
#define G_HUD_MESSAGE_Y   60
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

/* Queues the HUD for the next frame (once per g_update, after the camera
 * moved). */
void g_hud_draw(e_engine *e);

/* The frame rate of the last full window, in tenths; 0 before the first one
 * (tests). */
int g_hud_fps10(void);

#endif /* G_HUD_H */
