/*
 * faultlog.c — ring of the last FAULTLOG_SIZE trips in EEPROM.
 *
 * Format: magic, head (index of the next slot), count, entries. The whole
 * block lives in RAM too (~75 bytes); EEPROM is written with
 * eeprom_update_block, i.e. only the bytes that changed.
 */
#include "faultlog.h"

#include <avr/eeprom.h>

#define FAULTLOG_EE_ADDR  0x290u
#define FAULTLOG_MAGIC    0xA7u

typedef struct {
    uint8_t          magic;
    uint8_t          head;
    uint8_t          count;
    faultlog_entry_t e[FAULTLOG_SIZE];
} faultlog_image_t;

_Static_assert(FAULTLOG_EE_ADDR + sizeof(faultlog_image_t) <= 0x300u,
               "fault log overlaps the settings block");

static faultlog_image_t s_log;
static bool s_dirty;

void faultlog_init(void)
{
    eeprom_read_block(&s_log, (const void *)FAULTLOG_EE_ADDR, sizeof s_log);
    if (s_log.magic != FAULTLOG_MAGIC || s_log.head >= FAULTLOG_SIZE ||
        s_log.count > FAULTLOG_SIZE) {
        s_log.magic = FAULTLOG_MAGIC;
        s_log.head = 0;
        s_log.count = 0;
    }
    s_dirty = false;
}

void faultlog_add(uint8_t cause, const prot_snapshot_t *v)
{
    s_log.e[s_log.head].cause = cause;
    s_log.e[s_log.head].v = *v;
    s_log.head = (uint8_t)((s_log.head + 1u) % FAULTLOG_SIZE);
    if (s_log.count < FAULTLOG_SIZE) {
        s_log.count++;
    }
    s_dirty = true;
}

void faultlog_service(void)
{
    if (s_dirty) {
        eeprom_update_block(&s_log, (void *)FAULTLOG_EE_ADDR, sizeof s_log);
        s_dirty = false;
    }
}

uint8_t faultlog_count(void)
{
    return s_log.count;
}

const faultlog_entry_t *faultlog_get(uint8_t i)
{
    if (i >= s_log.count) {
        return 0;
    }
    uint8_t k = (uint8_t)((s_log.head + FAULTLOG_SIZE - 1u - i) % FAULTLOG_SIZE);
    return &s_log.e[k];
}

void faultlog_clear(void)
{
    s_log.count = 0;
    s_log.head = 0;
    s_dirty = true;
}
