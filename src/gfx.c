/*
 * gfx.c — page-wise drawing primitives, text with UTF-8 decoding.
 *
 * A glyph is placed into the page by shifting its column: if the text starts
 * at row y and the page starts at row 8·page, the column is shifted by
 * y − 8·page (either way) and cut to 8 bits. With scale 2 the column is
 * first stretched vertically (every bit twice) and repeated twice
 * horizontally.
 */
#include "gfx.h"
#include "font.h"

#include <avr/pgmspace.h>

static uint8_t *s_buf;
static int16_t  s_y0;      /* first row of the current page */

void gfx_begin(uint8_t *buf, uint8_t page)
{
    s_buf = buf;
    s_y0 = (int16_t)(page * 8u);
    for (uint8_t i = 0; i < GFX_W; i++) {
        buf[i] = 0;
    }
}

/** Mask of rows y0..y1 that fall into the current page (0 — none). */
static uint8_t row_mask(int16_t y0, int16_t y1)
{
    int16_t a = y0 - s_y0;
    int16_t b = y1 - s_y0;
    if (b < 0 || a > 7 || a > b) {
        return 0;
    }
    if (a < 0) a = 0;
    if (b > 7) b = 7;
    return (uint8_t)((0xFFu >> (7 - (b - a))) << a);
}

static void apply(int16_t x0, int16_t y0, int16_t x1, int16_t y1, bool inv)
{
    uint8_t m = row_mask(y0, y1);
    if (m == 0u) {
        return;
    }
    if (x0 < 0) x0 = 0;
    if (x1 > GFX_W - 1) x1 = GFX_W - 1;
    for (int16_t x = x0; x <= x1; x++) {
        if (inv) s_buf[x] ^= m;
        else     s_buf[x] |= m;
    }
}

void gfx_fill(int16_t x0, int16_t y0, int16_t x1, int16_t y1)   { apply(x0, y0, x1, y1, false); }
void gfx_invert(int16_t x0, int16_t y0, int16_t x1, int16_t y1) { apply(x0, y0, x1, y1, true); }
void gfx_hline(int16_t x0, int16_t x1, int16_t y)               { apply(x0, y, x1, y, false); }
void gfx_vline(int16_t x, int16_t y0, int16_t y1)               { apply(x, y0, x, y1, false); }

void gfx_rect(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
    gfx_hline(x0, x1, y0);
    gfx_hline(x0, x1, y1);
    gfx_vline(x0, y0, y1);
    gfx_vline(x1, y0, y1);
}

/* ---- Text ----------------------------------------------------------------- */

static uint8_t rd(const char *p, bool pgm)
{
    return pgm ? (uint8_t)pgm_read_byte(p) : (uint8_t)*p;
}

/** Next character of the string in font encoding; 0 — end of string. */
static uint8_t next_code(const char **p, bool pgm)
{
    uint8_t b = rd(*p, pgm);
    if (b == 0u) {
        return 0;
    }
    (*p)++;
    if (b < 0x80u) {
        return b;
    }
    uint8_t n = rd(*p, pgm);
    if (n == 0u) {
        return '?';
    }
    (*p)++;
    if (b == 0xD0u) {                             /* U+0400..U+043F */
        if (n == 0x81u) return FONT_YO_UP;
        if (n >= 0x90u && n <= 0xBFu) return (uint8_t)(FONT_CYR_BASE + (n - 0x90u));
    } else if (b == 0xD1u) {                      /* U+0440..U+047F */
        if (n == 0x91u) return FONT_YO_LO;
        if (n >= 0x80u && n <= 0x8Fu) return (uint8_t)(FONT_CYR_BASE + 48u + (n - 0x80u));
    } else if (b == 0xC2u && n == 0xB0u) {
        return FONT_DEGREE;
    }
    return '?';
}

static bool narrow(uint8_t c)
{
    return c == '.' || c == ':';
}

/** Glyph width (without the gap) in font columns. */
static uint8_t glyph_cols(uint8_t c)
{
    return narrow(c) ? 2u : FONT_W;
}

/** Stretch a column vertically by two: bit i -> bits 2i and 2i+1. */
static uint16_t stretch2(uint8_t b)
{
    uint16_t r = 0;
    for (uint8_t i = 0; i < 8u; i++) {
        if (b & (1u << i)) {
            r |= (uint16_t)(3u << (2u * i));
        }
    }
    return r;
}

static int16_t draw_glyph(int16_t x, int16_t y, uint8_t c, uint8_t scale)
{
    uint8_t idx = font_index(c);
    uint8_t first = narrow(c) ? 1u : 0u;   /* narrow glyphs have their dots in columns 1–2 */
    uint8_t cols = glyph_cols(c);
    int16_t sh = y - s_y0;
    for (uint8_t i = 0; i < cols; i++) {
        uint8_t raw = pgm_read_byte(&FONT_5X8[idx][first + i]);
        uint32_t v = (scale == 2u) ? stretch2(raw) : raw;
        uint8_t out;
        if (sh >= 0) {
            out = (sh > 7) ? 0u : (uint8_t)(v << sh);
        } else {
            out = (sh < -16) ? 0u : (uint8_t)(v >> (-sh));
        }
        for (uint8_t r = 0; r < scale; r++) {
            int16_t px = (int16_t)(x + i * scale + r);
            if (out != 0u && px >= 0 && px < GFX_W) {
                s_buf[px] |= out;
            }
        }
    }
    return (int16_t)(x + (cols + 1u) * scale);
}

static int16_t text(int16_t x, int16_t y, const char *s, uint8_t scale, bool pgm)
{
    int16_t h = (int16_t)(FONT_H * scale);
    bool visible = (y < s_y0 + 8) && (y + h > s_y0);
    uint8_t c;
    while ((c = next_code(&s, pgm)) != 0u) {
        if (visible) {
            x = draw_glyph(x, y, c, scale);
        } else {
            x = (int16_t)(x + (glyph_cols(c) + 1u) * scale);
        }
    }
    return x;
}

static int16_t width(const char *s, uint8_t scale, bool pgm)
{
    int16_t w = 0;
    uint8_t c;
    while ((c = next_code(&s, pgm)) != 0u) {
        w = (int16_t)(w + (glyph_cols(c) + 1u) * scale);
    }
    return (w > 0) ? (int16_t)(w - scale) : 0;
}

int16_t gfx_text(int16_t x, int16_t y, const char *s, uint8_t scale)     { return text(x, y, s, scale, false); }
int16_t gfx_text_P(int16_t x, int16_t y, const char *s_P, uint8_t scale) { return text(x, y, s_P, scale, true); }
int16_t gfx_width(const char *s, uint8_t scale)     { return width(s, scale, false); }
int16_t gfx_width_P(const char *s_P, uint8_t scale) { return width(s_P, scale, true); }
