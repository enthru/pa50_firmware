/*
 * oled.h — SSD1306 128×64 display at I2C 0x3C (connector U10).
 *
 * Transfer only: ui.c draws the frame page by page (gfx.h) and sends it in
 * OLED_CHUNK-byte pieces — each call blocks for at most ~3.5 ms at 100 kHz,
 * so the main loop is not held up. Page addressing (0xB0 + page).
 *
 * Noise immunity: a 50 W stage sits next to it, and RF pickup can corrupt
 * the display controller's registers. So the settings are resent at the
 * start of every frame (without turning the display off — no flicker), and
 * on a bus error the display is considered gone and is fully re-initialised
 * after a pause.
 */
#ifndef OLED_H
#define OLED_H

#include <stdbool.h>
#include <stdint.h>

#define OLED_ADDR    0x3Cu
#define OLED_WIDTH   128u
#define OLED_PAGES   8u
/** Data bytes per oled_write() call: 32 bytes + address ~3.5 ms. */
#define OLED_CHUNK   32u

/** Set up TWI. The display itself is configured in oled_frame_begin(). */
void oled_init(void);

/**
 * Begin a frame: send the controller settings (after an error or on the first
 * call — a full initialisation with the display off). ~2 ms.
 * @param contrast contrast 0..255 (brightness).
 * @return false if the display did not answer.
 */
bool oled_frame_begin(uint8_t contrast);

/** Write n (≤ OLED_CHUNK) bytes into page `page` starting at column col. */
bool oled_write(uint8_t page, uint8_t col, const uint8_t *data, uint8_t n);

/** The frame has been sent completely: after the first frame following
 *  initialisation, turn the display on (until then its RAM held garbage). */
void oled_frame_end(void);

/** Record a bus error: the next oled_frame_begin() does a full initialisation. */
void oled_mark_offline(void);

#endif
