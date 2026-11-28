/*
 * oled.c — sending frames to the SSD1306.
 *
 * The configuration sequence is the one verified in oledprobe_main.c
 * (SSD1306 datasheet, "Software Configuration"), without AE/AF: the display
 * is turned on only after the first complete frame.
 */
#include "oled.h"
#include "i2c.h"

#include <avr/pgmspace.h>

#define OLED_CTRL_CMD   0x00u   /* control byte: commands follow */
#define OLED_CTRL_DATA  0x40u   /* control byte: RAM data follows */
#define OLED_CMD_OFF    0xAEu
#define OLED_CMD_ON     0xAFu
#define OLED_CMD_CONTRAST 0x81u

/* Clock, multiplex 64, offset 0, start line 0, charge pump (8D 14),
 * page addressing (20 02), remap A1/C8, COM DA 12, pre-charge,
 * VCOMH, display from RAM, not inverted. Contrast is sent separately. */
static const uint8_t OLED_CONFIG[] PROGMEM = {
    0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14,
    0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12, 0xD9, 0xF1,
    0xDB, 0x40, 0xA4, 0xA6
};

static bool s_ready;   /* initialised since the last error */
static bool s_on;      /* display switched on (AF) */

void oled_init(void)
{
    i2c_init();
    s_ready = false;
    s_on = false;
}

void oled_mark_offline(void)
{
    s_ready = false;
    s_on = false;
}

/** Begin a transfer with control byte ctrl. */
static bool begin(uint8_t ctrl)
{
    if (i2c_start_write(OLED_ADDR) != I2C_OK) {
        i2c_stop();
        return false;
    }
    return i2c_write(ctrl) == I2C_OK;
}

static bool finish(bool ok)
{
    i2c_stop();
    if (!ok) {
        oled_mark_offline();
    }
    return ok;
}

bool oled_frame_begin(uint8_t contrast)
{
    bool ok = begin(OLED_CTRL_CMD);
    if (ok && !s_ready) {
        ok = (i2c_write(OLED_CMD_OFF) == I2C_OK);
    }
    for (uint8_t i = 0; ok && i < sizeof OLED_CONFIG; i++) {
        ok = (i2c_write(pgm_read_byte(&OLED_CONFIG[i])) == I2C_OK);
    }
    ok = ok && i2c_write(OLED_CMD_CONTRAST) == I2C_OK && i2c_write(contrast) == I2C_OK;
    if (ok && s_on) {
        ok = (i2c_write(OLED_CMD_ON) == I2C_OK);
    }
    if (!finish(ok)) {
        return false;
    }
    s_ready = true;
    return true;
}

bool oled_write(uint8_t page, uint8_t col, const uint8_t *data, uint8_t n)
{
    bool ok = begin(OLED_CTRL_CMD) &&
              i2c_write((uint8_t)(0xB0u | (page & 7u))) == I2C_OK &&
              i2c_write((uint8_t)(0x00u | (col & 0x0Fu))) == I2C_OK &&
              i2c_write((uint8_t)(0x10u | (col >> 4))) == I2C_OK;
    if (!finish(ok)) {
        return false;
    }
    ok = begin(OLED_CTRL_DATA);
    for (uint8_t i = 0; ok && i < n; i++) {
        ok = (i2c_write(data[i]) == I2C_OK);
    }
    return finish(ok);
}

void oled_frame_end(void)
{
    if (s_ready && !s_on) {
        bool ok = begin(OLED_CTRL_CMD) && i2c_write(OLED_CMD_ON) == I2C_OK;
        if (finish(ok)) {
            s_on = true;
        }
    }
}
