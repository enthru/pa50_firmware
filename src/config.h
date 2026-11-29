/*
 * config.h — user settings in EEPROM (menu, last band).
 *
 * Stored as one structure with a marker, a version and CRC-16. On a bad CRC
 * or a different version the defaults are loaded. Calibration coefficients
 * are a separate block in calib.c, so resetting the menu settings does not
 * touch them.
 *
 * EEPROM survives reflashing: hfuse 0xD6, EESAVE programmed.
 * Cells 0x000..0x283 hold data of the factory firmware (saved in
 * backup/orig_eeprom.hex); our block starts at 0x300 (CONFIG_EE_ADDR in config.c).
 */
#ifndef CONFIG_H
#define CONFIG_H

#include "band.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum { BANDMODE_AUTO = 0, BANDMODE_ICOM, BANDMODE_XGU, BANDMODE_COUNT } band_mode_t;
typedef enum { LANG_EN = 0, LANG_RU, LANG_COUNT } lang_t;

/** TX hang time steps, ms (0 = off). */
#define CONFIG_HANG_STEPS_MS  { 0u, 100u, 200u, 300u, 500u, 750u, 1000u, 1500u, 2000u, 3000u }
#define CONFIG_HANG_STEP_COUNT  10u
#define CONFIG_HANG_DEFAULT_IDX 3u     /* 300 ms */

/** Peak hold: 0 off, 1..3 s, CONFIG_PEAK_UNTIL_TX — until the next carrier
 *  starts. */
#define CONFIG_PEAK_COUNT        5u
#define CONFIG_PEAK_UNTIL_TX     4u
/** Display brightness steps (shown as 1..4). */
#define CONFIG_BRIGHTNESS_COUNT  4u

/** Power protection limit: 50 or 60 W (owner's decision). */
#define CONFIG_PWR_LIMITS_W      { 50u, 60u }
#define CONFIG_PWR_LIMIT_COUNT   2u
/** SWR protection limit ×100: 1.5 / 2.0 / 2.5 (owner's decision). */
#define CONFIG_SWR_LIMITS_X100   { 150u, 200u, 250u }
#define CONFIG_SWR_LIMIT_COUNT   3u

/** TX timeout steps, minutes (0 = off): continuous PA on-time (TX + HANG)
 *  longer than this trips PROT_TX_TIMEOUT — protection against a stuck PTT
 *  or a forgotten carrier. */
#define CONFIG_TXTO_STEPS_MIN    { 0u, 1u, 2u, 3u, 5u, 10u }
#define CONFIG_TXTO_COUNT        6u
#define CONFIG_TXTO_DEFAULT_IDX  4u     /* 5 min */

/** Screensaver delay steps, minutes (0 = off): after this long without TX,
 *  carrier, faults or presses the main screen is replaced by falling snow
 *  (a static OLED image burns in over months). */
#define CONFIG_SAVER_STEPS_MIN   { 0u, 1u, 3u, 5u, 10u }
#define CONFIG_SAVER_COUNT       5u
#define CONFIG_SAVER_DEFAULT_IDX 3u     /* 5 min */

/** Sound: off / alerts only (protection, near the limit) / all
 *  (also the button hold tick). */
typedef enum { SOUND_OFF = 0, SOUND_ALERTS, SOUND_ALL, SOUND_COUNT } sound_mode_t;

typedef struct {
    uint8_t band_mode;    /* band_mode_t */
    uint8_t hang_idx;     /* index into CONFIG_HANG_STEPS_MS */
    uint8_t peak_idx;     /* peak hold, see CONFIG_PEAK_COUNT */
    uint8_t brightness;   /* 0..3 */
    uint8_t sound;        /* sound_mode_t */
    uint8_t lang;         /* lang_t */
    uint8_t last_band;    /* band_t: filter selected after power-up */
    uint8_t pwr_limit;    /* index into CONFIG_PWR_LIMITS_W */
    uint8_t swr_limit;    /* index into CONFIG_SWR_LIMITS_X100 */
    uint8_t manual_band;  /* band_t: BAND_NONE = automatic by frequency,
                             otherwise the LPF of this band is used without
                             measuring the frequency */
    uint8_t txto_idx;     /* index into CONFIG_TXTO_STEPS_MIN */
    uint8_t saver_idx;    /* index into CONFIG_SAVER_STEPS_MIN */
} config_t;

/** Load settings from EEPROM (or the defaults). Call once at start-up,
 *  before the first config_get(). */
void config_init(void);

/** Current settings (RAM copy). */
const config_t *config_get(void);

/** Change settings in RAM and write them to EEPROM. Range-checks the fields
 *  (replaces invalid ones with defaults). Blocks while the changed bytes are
 *  written: ~3.4 ms per byte (datasheet, tWD_EEPROM). */
void config_set(const config_t *cfg);

/** Hang time of the quick switch (triple click on the main screen), ms. */
#define CONFIG_HANG_LONG_MS     1500u

/** TX hang time in effect, ms: the menu setting, or CONFIG_HANG_LONG_MS while
 *  the quick switch is on. */
uint16_t config_hang_ms(void);

/** Quick hang switch (main screen, for CW/digital -> SSB): on — the hang time
 *  is CONFIG_HANG_LONG_MS instead of the menu value. Kept in RAM only:
 *  after power-up it is off. */
void config_hang_long_set(bool on);
bool config_hang_long(void);

/** Power protection limit for the current setting, mW. */
uint32_t config_power_limit_mw(void);

/** SWR protection limit for the current setting, ×100. */
uint16_t config_swr_limit_x100(void);

/** Screensaver delay for the current setting, ms (0 = off). */
uint32_t config_saver_ms(void);

/** TX timeout for the current setting, ms (0 = off). */
uint32_t config_tx_timeout_ms(void);

/** Default values (for "Factory reset"). */
void config_defaults(config_t *cfg);

#endif
