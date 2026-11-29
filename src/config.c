/*
 * config.c — loading/saving settings with integrity checking.
 *
 * EEPROM format (from address CONFIG_EE_ADDR):
 *   uint16_t magic   — CONFIG_MAGIC, tells our block from foreign data;
 *   uint8_t  version — CONFIG_VERSION, bumped when the format changes;
 *   config_t data;
 *   uint16_t crc     — CRC-16 (polynomial 0xA001, avr-libc _crc16_update)
 *                      over magic, version and data.
 * Written with eeprom_update_*: only changed bytes are erased and written —
 * less wear and shorter blocking.
 */
#include "config.h"

#include <avr/eeprom.h>
#include <stddef.h>
#include <util/crc16.h>

/* Address of our block. The factory firmware used scattered cells up to 0x283
 * (backup/orig_eeprom.hex); it did not use 0x300..0x3FF — we write there
 * without overwriting its data. Calibration (calib.c) starts at 0x340. */
#define CONFIG_EE_ADDR   0x300u
#define CONFIG_MAGIC     0x5041u   /* 'PA' */
#define CONFIG_VERSION   4u   /* 4: manual band, TX timeout */

#define CONFIG_BRIGHTNESS_DEFAULT 2u

typedef struct {
    uint16_t magic;
    uint8_t  version;
    config_t data;
    uint16_t crc;
} config_image_t;

static const uint16_t HANG_STEPS_MS[CONFIG_HANG_STEP_COUNT] = CONFIG_HANG_STEPS_MS;
_Static_assert(sizeof HANG_STEPS_MS / sizeof HANG_STEPS_MS[0] == CONFIG_HANG_STEP_COUNT,
               "CONFIG_HANG_STEP_COUNT does not match the table");

static const uint8_t  PWR_LIMITS_W[CONFIG_PWR_LIMIT_COUNT]   = CONFIG_PWR_LIMITS_W;
static const uint16_t SWR_LIMITS_X100[CONFIG_SWR_LIMIT_COUNT] = CONFIG_SWR_LIMITS_X100;

static const uint8_t  TXTO_MIN[CONFIG_TXTO_COUNT] = CONFIG_TXTO_STEPS_MIN;
static const uint8_t  SAVER_MIN[CONFIG_SAVER_COUNT] = CONFIG_SAVER_STEPS_MIN;

static config_t s_cfg;

static uint16_t image_crc(const config_image_t *img)
{
    const uint8_t *p = (const uint8_t *)img;
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < offsetof(config_image_t, crc); i++) {
        crc = _crc16_update(crc, p[i]);
    }
    return crc;
}

void config_defaults(config_t *cfg)
{
    cfg->band_mode  = BANDMODE_AUTO;
    cfg->hang_idx   = CONFIG_HANG_DEFAULT_IDX;
    cfg->peak_idx   = 0;
    cfg->brightness = CONFIG_BRIGHTNESS_DEFAULT;
    cfg->sound      = SOUND_ALL;
    cfg->lang       = LANG_EN;
    cfg->last_band  = BAND_NONE;
    cfg->pwr_limit  = CONFIG_PWR_LIMIT_COUNT - 1u;   /* 60 W */
    cfg->swr_limit  = CONFIG_SWR_LIMIT_COUNT - 1u;   /* 2.5 */
    cfg->manual_band = BAND_NONE;
    cfg->txto_idx   = CONFIG_TXTO_DEFAULT_IDX;
    cfg->saver_idx  = CONFIG_SAVER_DEFAULT_IDX;
}

/** Replace out-of-range values with the defaults. */
static void sanitize(config_t *cfg)
{
    config_t def;
    config_defaults(&def);
    if (cfg->band_mode >= BANDMODE_COUNT)           cfg->band_mode  = def.band_mode;
    if (cfg->hang_idx >= CONFIG_HANG_STEP_COUNT)    cfg->hang_idx   = def.hang_idx;
    if (cfg->peak_idx >= CONFIG_PEAK_COUNT)         cfg->peak_idx   = def.peak_idx;
    if (cfg->brightness >= CONFIG_BRIGHTNESS_COUNT) cfg->brightness = def.brightness;
    if (cfg->sound >= SOUND_COUNT)                  cfg->sound      = def.sound;
    if (cfg->pwr_limit >= CONFIG_PWR_LIMIT_COUNT)   cfg->pwr_limit  = def.pwr_limit;
    if (cfg->swr_limit >= CONFIG_SWR_LIMIT_COUNT)   cfg->swr_limit  = def.swr_limit;
    if (cfg->manual_band >= BAND_COUNT)             cfg->manual_band = def.manual_band;
    if (cfg->txto_idx >= CONFIG_TXTO_COUNT)         cfg->txto_idx   = def.txto_idx;
    if (cfg->saver_idx >= CONFIG_SAVER_COUNT)       cfg->saver_idx  = def.saver_idx;
    if (cfg->lang >= LANG_COUNT)                    cfg->lang       = def.lang;
    if (cfg->last_band >= BAND_COUNT)               cfg->last_band  = def.last_band;
}

void config_init(void)
{
    config_image_t img;
    eeprom_read_block(&img, (const void *)CONFIG_EE_ADDR, sizeof img);
    if (img.magic == CONFIG_MAGIC && img.version == CONFIG_VERSION &&
        img.crc == image_crc(&img)) {
        s_cfg = img.data;
        sanitize(&s_cfg);
    } else {
        config_defaults(&s_cfg);
    }
}

const config_t *config_get(void)
{
    return &s_cfg;
}

void config_set(const config_t *cfg)
{
    s_cfg = *cfg;
    sanitize(&s_cfg);

    config_image_t img;
    img.magic   = CONFIG_MAGIC;
    img.version = CONFIG_VERSION;
    img.data    = s_cfg;
    img.crc     = image_crc(&img);
    eeprom_update_block(&img, (void *)CONFIG_EE_ADDR, sizeof img);
}

static bool s_hang_long;

uint16_t config_hang_ms(void)
{
    return s_hang_long ? CONFIG_HANG_LONG_MS : HANG_STEPS_MS[s_cfg.hang_idx];
}

void config_hang_long_set(bool on)
{
    s_hang_long = on;
}

bool config_hang_long(void)
{
    return s_hang_long;
}

uint32_t config_power_limit_mw(void)
{
    return (uint32_t)PWR_LIMITS_W[s_cfg.pwr_limit] * 1000UL;
}

uint16_t config_swr_limit_x100(void)
{
    return SWR_LIMITS_X100[s_cfg.swr_limit];
}

uint32_t config_tx_timeout_ms(void)
{
    return (uint32_t)TXTO_MIN[s_cfg.txto_idx] * 60000UL;
}

uint32_t config_saver_ms(void)
{
    return (uint32_t)SAVER_MIN[s_cfg.saver_idx] * 60000UL;
}
