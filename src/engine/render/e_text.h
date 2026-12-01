/*
 * e_text.h - the 2D layer drawn over the 3D image: text in the game's bitmap
 * font (e_font) and plain rectangles (docs/formats.md section 7).
 *
 * Internal to the engine: the renderer owns one e_overlay, the game fills it
 * through e_draw_text and e_draw_rect (e_engine.h), and the renderer draws it
 * into every band after the 3D, then empties it. No allocation, no division.
 */
#ifndef E_TEXT_H
#define E_TEXT_H

#include "e_types.h"
#include "e_config.h"
#include "e_assets.h"
#include "e_raster.h"

/* One queued element: a line of text or a rectangle. 12 bytes. */
typedef struct e_overlay_item {
    int16_t x, y;      /* top left, screen pixels; a rectangle is already
                          clipped to the screen */
    int16_t w;         /* text: number of glyphs; rectangle: width in pixels;
                          image: index into e_ui_data.images */
    int16_t h;         /* rectangle: height in pixels; text: unused */
    e_color color;
    int16_t first;     /* text: index of its first glyph in e_overlay.glyphs;
                          else E_OVERLAY_* */
} e_overlay_item;

/* e_overlay_item.first of what is not a text. */
#define E_OVERLAY_RECT  (-1)
#define E_OVERLAY_DIM   (-2)
#define E_OVERLAY_IMAGE (-3)

/* The elements of one frame, drawn in the order they were added. */
typedef struct e_overlay {
    uint16_t nitems;
    uint16_t nglyphs;
    uint32_t dropped;  /* elements (rectangles, lines of text) lost because a
                          queue was full */
    e_overlay_item items[E_MAX_OVERLAY_ITEMS];
    uint8_t  glyphs[E_MAX_OVERLAY_CHARS];   /* glyph indices in the font */
} e_overlay;

/* Empties the queue (not the `dropped` count). */
void e_overlay_clear(e_overlay *o);

/*
 * Queues the UTF-8 string `text` with its top left corner at (x, y), one item
 * per line ('\n'; lines are font->h + 1 pixels apart). The glyphs are copied,
 * so the string may be a temporary. A character the font lacks shows as '?'.
 * Lines entirely off the screen are skipped, as are the glyphs past its right
 * edge; a line that does not fit in the queue is dropped and counted. Nothing
 * happens when `font` or `text` is NULL.
 */
void e_overlay_text(e_overlay *o, const e_font *font, int x, int y, const char *text,
                    e_color color);

/* Queues a filled rectangle, clipped to the screen (empty ones are ignored). */
void e_overlay_rect(e_overlay *o, int x, int y, int w, int h, e_color color);

/* Same, halving the brightness of what is there instead of filling. */
void e_overlay_dim(e_overlay *o, int x, int y, int w, int h);

/* Queues image `image` (e_ui_data.images, a valid index) with its top left
 * corner at (x, y), pixel for pixel. It is clipped when it is drawn. */
void e_overlay_image(e_overlay *o, int x, int y, int image);

/* Draws the queue into the rows of band `b`, over what is there. `font` is the
 * one the text was queued with (NULL: no text), `ui` holds the images. */
void e_overlay_draw(const e_overlay *o, const e_font *font, const e_ui_data *ui,
                    const e_band *b);

#endif /* E_TEXT_H */
