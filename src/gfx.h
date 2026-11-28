/*
 * gfx.h — drawing on the 128×64 display one page (8 rows) at a time.
 *
 * A full frame (1 KB) does not fit in RAM next to everything else, so the
 * screen is drawn page by page: for each page 0..7 the caller repeats the
 * whole drawing, and the primitives put into a 128-byte buffer only what
 * falls into the current page. A buffer byte is a column of 8 pixels,
 * bit 0 at the top (SSD1306 format).
 *
 * Pure logic with no hardware access: also builds on a PC (make preview).
 * Coordinates are inclusive; anything past the edge is clipped.
 */
#ifndef GFX_H_INCLUDED
#define GFX_H_INCLUDED

#include <stdbool.h>
#include <stdint.h>

#define GFX_W      128
#define GFX_H      64
#define GFX_PAGES  8u

/** Start page `page` (0..7): buffer buf (GFX_W bytes) is cleared. */
void gfx_begin(uint8_t *buf, uint8_t page);

/** Fill a rectangle. */
void gfx_fill(int16_t x0, int16_t y0, int16_t x1, int16_t y1);
/** Invert a rectangle (selection, inverted text). */
void gfx_invert(int16_t x0, int16_t y0, int16_t x1, int16_t y1);
void gfx_hline(int16_t x0, int16_t x1, int16_t y);
void gfx_vline(int16_t x, int16_t y0, int16_t y1);
/** Rectangle outline. */
void gfx_rect(int16_t x0, int16_t y0, int16_t x1, int16_t y1);

/**
 * UTF-8 text (ASCII, Cyrillic, "°") from RAM, top-left corner at (x, y).
 * scale 1 — 5×8 glyphs with a 6 px pitch; scale 2 — 10×16 with 12 px. The
 * period and colon are narrow (pitch 3 × scale) so "PWR:29.3" fits in large type.
 * @return x just past the last character.
 */
int16_t gfx_text(int16_t x, int16_t y, const char *s, uint8_t scale);
/** Same for a string in flash (PSTR / PROGMEM). */
int16_t gfx_text_P(int16_t x, int16_t y, const char *s_P, uint8_t scale);

/** Text width in pixels (without the gap after the last character). */
int16_t gfx_width(const char *s, uint8_t scale);
int16_t gfx_width_P(const char *s_P, uint8_t scale);

#endif
