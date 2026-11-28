/*
 * oledprobe_main.c — identifying the display controller (stage 2, diagnostics).
 *
 * The display on connector U10 answers at I2C address 0x3C. That address is
 * the same for SSD1306 and SH1106, which differ like this:
 *  - SSD1306: 128 RAM columns, all 128 visible;
 *  - SH1106:  132 RAM columns, columns 2..129 visible on a 128×64 panel.
 * The firmware alternately (every OLEDP_VARIANT_MS) initialises the display as
 * SSD1306 (column offset 0) and as SH1106 (offset 2) and draws the same
 * test: a border round the edge, a variant mark in the top-left corner
 * (1 or 2 squares) and a dotted line at mid-height (row 31).
 * The right variant is the one where the border is complete on all four sides
 * and there is no noise strip at the right edge. If the bottom border is not
 * visible and the dotted line ended up at the bottom — it is a 128×32 panel.
 *
 * Only commands in page addressing mode (0xB0+page) are used: both
 * controllers have it, unlike SSD1306 horizontal addressing.
 * Board outputs stay in the safe state (startup.c), no UART needed.
 */
#include "i2c.h"
#include "pins.h"
#include "timebase.h"

#include <avr/interrupt.h>
#include <avr/pgmspace.h>
#include <avr/wdt.h>
#include <stdbool.h>
#include <stdint.h>

#define OLED_ADDR           0x3Cu
#define OLED_CTRL_CMD       0x00u   /* control byte: commands follow */
#define OLED_CTRL_DATA      0x40u   /* control byte: RAM data follows */
#define OLED_WIDTH          128u
#define OLED_PAGES          8u      /* 64 rows / 8 bits per page */
#define OLED_SH1106_COL_OFS 2u      /* the SH1106 visible window starts at column 2 */

#define OLEDP_VARIANT_MS    6000u   /* how long each variant is shown */
#define OLEDP_MARK_W        12u     /* width of a mark square, columns */
#define OLEDP_MARK_GAP      4u
#define OLEDP_MID_PAGE      3u      /* page containing row 31 */
#define OLEDP_WDT_TIMEOUT   WDTO_1S /* full redraw ~8 × 130 bytes ~ 100 ms */

typedef enum { VARIANT_SSD1306 = 0, VARIANT_SH1106 = 1 } variant_t;

/* SSD1306 128×64 initialisation (SSD1306 datasheet, "Software Configuration",
 * typical sequence): display off, clock, multiplex 64, offset 0,
 * start line 0, charge pump on (8D 14), page addressing (20 02),
 * segment and COM remap (A1, C8) — the usual module orientation,
 * alternative COM pin layout (DA 12) for 64 rows, contrast, pre-charge,
 * VCOMH, display from RAM, not inverted, display on. */
static const uint8_t SSD1306_INIT[] PROGMEM = {
    0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14,
    0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12, 0x81, 0xCF, 0xD9, 0xF1,
    0xDB, 0x40, 0xA4, 0xA6, 0xAF
};

/* SH1106 128×64 initialisation (SH1106 datasheet): instead of the SSD1306
 * charge pump command (8D) — DC-DC control (AD 8B); there is no horizontal
 * addressing command, page addressing is the default. */
static const uint8_t SH1106_INIT[] PROGMEM = {
    0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0xAD, 0x8B,
    0xA1, 0xC8, 0xDA, 0x12, 0x81, 0x80, 0xD9, 0x22, 0xDB, 0x35,
    0xA4, 0xA6, 0xAF
};

/** Send a command sequence from flash. @return true on success. */
static bool oled_cmds_P(const uint8_t *seq_P, uint8_t len)
{
    if (i2c_start_write(OLED_ADDR) != I2C_OK) {
        i2c_stop();
        return false;
    }
    bool ok = (i2c_write(OLED_CTRL_CMD) == I2C_OK);
    for (uint8_t i = 0; ok && i < len; i++) {
        ok = (i2c_write(pgm_read_byte(&seq_P[i])) == I2C_OK);
    }
    i2c_stop();
    return ok;
}

/** Test image byte for page `page` and visible column col. */
static uint8_t pattern_byte(uint8_t page, uint8_t col, variant_t v)
{
    uint8_t b = 0;
    if (page == 0u) {
        b |= 0x01u;                                   /* top border */
    }
    if (page == OLED_PAGES - 1u) {
        b |= 0x80u;                                   /* bottom border */
    }
    if (page == OLEDP_MID_PAGE && (col % 4u) == 0u) {
        b |= 0x80u;                                   /* dotted line at row 31 */
    }
    if (col == 0u || col == OLED_WIDTH - 1u) {
        b = 0xFFu;                                    /* left/right border */
    }
    /* Variant mark: 1 square = SSD1306, 2 squares = SH1106. */
    uint8_t marks = (v == VARIANT_SSD1306) ? 1u : 2u;
    for (uint8_t m = 0; m < marks; m++) {
        uint8_t x0 = (uint8_t)(4u + m * (OLEDP_MARK_W + OLEDP_MARK_GAP));
        if ((page == 1u || page == 2u) && col >= x0 && col < x0 + OLEDP_MARK_W) {
            b = 0xFFu;
        }
    }
    return b;
}

/** Draw the test for variant v. Exactly 128 bytes are written per page,
 *  starting at RAM column col_ofs: on the SSD1306 the column pointer wraps
 *  to 0 after 127, so more than 128 bytes must not be written. */
static bool draw(variant_t v)
{
    uint8_t col_ofs = (v == VARIANT_SH1106) ? OLED_SH1106_COL_OFS : 0u;
    for (uint8_t page = 0; page < OLED_PAGES; page++) {
        wdt_reset();
        uint8_t addr[3] = {
            (uint8_t)(0xB0u | page),            /* page */
            (uint8_t)(0x00u | (col_ofs & 0x0Fu)),/* column, low 4 bits */
            (uint8_t)(0x10u | (col_ofs >> 4)),   /* column, high 4 bits */
        };
        if (i2c_start_write(OLED_ADDR) != I2C_OK) { i2c_stop(); return false; }
        bool ok = (i2c_write(OLED_CTRL_CMD) == I2C_OK);
        for (uint8_t i = 0; ok && i < sizeof addr; i++) {
            ok = (i2c_write(addr[i]) == I2C_OK);
        }
        i2c_stop();
        if (!ok) return false;

        if (i2c_start_write(OLED_ADDR) != I2C_OK) { i2c_stop(); return false; }
        ok = (i2c_write(OLED_CTRL_DATA) == I2C_OK);
        for (uint8_t col = 0; ok && col < OLED_WIDTH; col++) {
            ok = (i2c_write(pattern_byte(page, col, v)) == I2C_OK);
        }
        i2c_stop();
        if (!ok) return false;
    }
    return true;
}

int main(void)
{
    timebase_init();
    i2c_init();
    wdt_enable(OLEDP_WDT_TIMEOUT);
    sei();

    variant_t v = VARIANT_SSD1306;
    for (;;) {
        if (v == VARIANT_SSD1306) {
            (void)oled_cmds_P(SSD1306_INIT, sizeof SSD1306_INIT);
        } else {
            (void)oled_cmds_P(SH1106_INIT, sizeof SH1106_INIT);
        }
        (void)draw(v);

        uint32_t t0 = timebase_ms();
        while (!timebase_elapsed(t0, OLEDP_VARIANT_MS)) {
            wdt_reset();
        }
        v = (v == VARIANT_SSD1306) ? VARIANT_SH1106 : VARIANT_SSD1306;
    }
}
