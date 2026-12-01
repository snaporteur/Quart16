/*
 * e_text.c - the 2D layer (e_text.h): UTF-8 decoding, glyph lookup, the queue
 * and its drawing into the bands. Also e_text_width and e_text (e_engine.h),
 * which only read the game data.
 */
#include "e_text.h"
#include "e_engine.h"

#include <stddef.h>

E_STATIC_ASSERT(sizeof(e_overlay_item) == 12, e_overlay_item_is_12_bytes);
E_STATIC_ASSERT(E_MAX_OVERLAY_CHARS <= 0x7FFF, glyph_positions_fit_in_int16);

/*
 * The code point at *s and moves *s past it. A byte that is not the start of a
 * complete sequence gives U+FFFD and moves by one, so that decoding always
 * ends at the terminating 0 and never reads past it.
 */
static uint32_t e_utf8_next(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = p[0];
    int n, i;
    if (c < 0x80u) {
        *s += 1;
        return c;
    }
    if ((c & 0xE0u) == 0xC0u) {
        n = 1;
        c &= 0x1Fu;
    } else if ((c & 0xF0u) == 0xE0u) {
        n = 2;
        c &= 0x0Fu;
    } else if ((c & 0xF8u) == 0xF0u) {
        n = 3;
        c &= 0x07u;
    } else {
        *s += 1;
        return 0xFFFDu;
    }
    for (i = 1; i <= n; i++) {
        if ((p[i] & 0xC0u) != 0x80u) {
            *s += 1;
            return 0xFFFDu;
        }
        c = (c << 6) | (p[i] & 0x3Fu);
    }
    *s += n + 1;
    return c;
}

/* The glyph of code point `c`, or -1 (binary search: the codes are sorted). */
static int e_glyph_find(const e_font *f, uint32_t c)
{
    int lo = 0, hi = (int)f->nglyphs - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (f->codes[mid] == c) return mid;
        if (f->codes[mid] < c) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

void e_overlay_clear(e_overlay *o)
{
    o->nitems = 0;
    o->nglyphs = 0;
}

void e_overlay_text(e_overlay *o, const e_font *font, int x, int y, const char *text,
                    e_color color)
{
    int fallback;
    if (font == NULL || text == NULL || x >= E_SCREEN_W) return;
    fallback = e_glyph_find(font, '?');
    while (*text != '\0' && y < E_SCREEN_H) {
        /* A line that is off the screen is only skipped over. */
        int shown = y + font->h > 0;
        int n = 0, gx = x, full = 0;
        int first = o->nglyphs;
        while (*text != '\0' && *text != '\n') {
            uint32_t c = e_utf8_next(&text);
            int g;
            /* Glyphs left of the screen are dropped here, so that x stays
             * small whatever the caller passes. */
            if (gx <= -(int)font->w) {
                gx += font->w;
                continue;
            }
            if (!shown || gx >= E_SCREEN_W) continue;
            g = e_glyph_find(font, c);
            if (g < 0) g = fallback;
            if (g < 0) g = 0;
            if (first + n >= E_MAX_OVERLAY_CHARS) {
                full = 1;
                continue;
            }
            o->glyphs[first + n] = (uint8_t)g;
            n++;
            gx += font->w;
        }
        if (full || (n > 0 && o->nitems >= E_MAX_OVERLAY_ITEMS)) {
            o->dropped++;
        } else if (n > 0) {
            e_overlay_item *it = &o->items[o->nitems++];
            it->x = (int16_t)(gx - n * font->w);
            it->y = (int16_t)y;
            it->w = (int16_t)n;
            it->h = 0;
            it->color = color;
            it->first = (int16_t)first;
            o->nglyphs = (uint16_t)(first + n);
        }
        if (*text == '\n') {
            text++;
            y += font->h + 1;
        }
    }
}

static void e_overlay_box(e_overlay *o, int x, int y, int w, int h, e_color color, int kind)
{
    e_overlay_item *it;
    if (w <= 0 || h <= 0 || x >= E_SCREEN_W || y >= E_SCREEN_H) return;
    /* A positive size plus a negative position cannot overflow. */
    if (x < 0) {
        w += x;
        if (w <= 0) return;
        x = 0;
    }
    if (y < 0) {
        h += y;
        if (h <= 0) return;
        y = 0;
    }
    if (w > E_SCREEN_W - x) w = E_SCREEN_W - x;
    if (h > E_SCREEN_H - y) h = E_SCREEN_H - y;
    if (o->nitems >= E_MAX_OVERLAY_ITEMS) {
        o->dropped++;
        return;
    }
    it = &o->items[o->nitems++];
    it->x = (int16_t)x;
    it->y = (int16_t)y;
    it->w = (int16_t)w;
    it->h = (int16_t)h;
    it->color = color;
    it->first = (int16_t)kind;
}

void e_overlay_rect(e_overlay *o, int x, int y, int w, int h, e_color color)
{
    e_overlay_box(o, x, y, w, h, color, E_OVERLAY_RECT);
}

void e_overlay_dim(e_overlay *o, int x, int y, int w, int h)
{
    e_overlay_box(o, x, y, w, h, 0, E_OVERLAY_DIM);
}

void e_overlay_image(e_overlay *o, int x, int y, int image)
{
    e_overlay_item *it;
    if (x <= -E_SCREEN_W || x >= E_SCREEN_W || y <= -E_SCREEN_H || y >= E_SCREEN_H) return;
    if (o->nitems >= E_MAX_OVERLAY_ITEMS) {
        o->dropped++;
        return;
    }
    it = &o->items[o->nitems++];
    it->x = (int16_t)x;
    it->y = (int16_t)y;
    it->w = (int16_t)image;
    it->h = 0;
    it->color = 0;
    it->first = E_OVERLAY_IMAGE;
}

/* The rows of an image that are in the band, cut at the edges of the screen. */
static void e_overlay_draw_image(const e_overlay_item *it, const e_ui_image *m, const e_band *b)
{
    int x0 = it->x > 0 ? it->x : 0;
    int x1 = it->x + m->w < E_SCREEN_W ? it->x + m->w : E_SCREEN_W;
    int y0 = it->y > b->y0 ? it->y : b->y0;
    int y1 = it->y + m->h < b->y0 + b->h ? it->y + m->h : b->y0 + b->h;
    const e_color *pal = m->palette;
    int x, y;
    for (y = y0; y < y1; y++) {
        e_color *line = b->color + (y - b->y0) * b->stride;
        const uint8_t *src = m->texels + (y - it->y) * m->w;
        if (m->transparent) {
            for (x = x0; x < x1; x++) {
                unsigned t = src[x - it->x];
                if (t != 0) line[x] = pal[t];
            }
        } else {
            for (x = x0; x < x1; x++) line[x] = pal[src[x - it->x]];
        }
    }
}

void e_overlay_draw(const e_overlay *o, const e_font *font, const e_ui_data *ui,
                    const e_band *b)
{
    int i;
    for (i = 0; i < o->nitems; i++) {
        const e_overlay_item *it = &o->items[i];
        int h = it->first < 0 ? it->h : font != NULL ? font->h : 0;
        int y0 = it->y > b->y0 ? it->y : b->y0;
        int y1 = it->y + h < b->y0 + b->h ? it->y + h : b->y0 + b->h;
        int y;
        if (it->first == E_OVERLAY_IMAGE) {
            if (ui != NULL) e_overlay_draw_image(it, &ui->images[it->w], b);
            continue;
        }
        for (y = y0; y < y1; y++) {
            e_color *line = b->color + (y - b->y0) * b->stride;
            int x = it->x, k, col;
            if (it->first == E_OVERLAY_DIM) {
                for (col = 0; col < it->w; col++) {
                    line[x + col] = (e_color)((line[x + col] & 0xF7DEu) >> 1);
                }
                continue;
            }
            if (it->first < 0) {
                for (col = 0; col < it->w; col++) line[x + col] = it->color;
                continue;
            }
            for (k = 0; k < it->w; k++, x += font->w) {
                unsigned g = o->glyphs[it->first + k];
                unsigned bits = font->rows[g * font->h + (unsigned)(y - it->y)];
                for (col = 0; bits != 0 && col < font->w; col++, bits = (bits << 1) & 0xFFu) {
                    if ((bits & 0x80u) && (unsigned)(x + col) < (unsigned)E_SCREEN_W) {
                        line[x + col] = it->color;
                    }
                }
            }
        }
    }
}

int e_text_width(const e_game_data *d, const char *text)
{
    int n = 0, widest = 0;
    if (d == NULL || d->font == NULL || text == NULL) return 0;
    while (*text != '\0') {
        if (e_utf8_next(&text) == '\n') {
            n = 0;
        } else if (++n > widest) {
            widest = n;
        }
    }
    return widest * d->font->w;
}

const char *e_text(const e_game_data *d, int id)
{
    if (d == NULL || id < 0 || id >= d->ntexts) return "";
    return d->texts[id];
}
