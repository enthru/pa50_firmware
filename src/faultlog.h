/*
 * faultlog.h — the last protection trips, kept in EEPROM.
 *
 * Each entry holds the trip cause (PROT_* bits that tripped together) and the
 * values at that moment: forward power, SWR, frequency, heatsink temperature.
 * Shown in the menu (Fault log) and over UART (log). Useful after a failure:
 * what happened right before it.
 *
 * EEPROM: block at FAULTLOG_EE_ADDR (0x290), below the settings (0x300) and
 * above the factory firmware data (up to 0x283).
 */
#ifndef FAULTLOG_H
#define FAULTLOG_H

#include "protect.h"

#include <stdbool.h>
#include <stdint.h>

#define FAULTLOG_SIZE  8u

typedef struct {
    uint8_t         cause;   /* PROT_* mask, 0 — empty */
    prot_snapshot_t v;
} faultlog_entry_t;

/** Load the log from EEPROM (an invalid block reads as empty). */
void faultlog_init(void);

/** Add an entry (in RAM at once; to EEPROM by faultlog_service()). */
void faultlog_add(uint8_t cause, const prot_snapshot_t *v);

/** Write a pending change to EEPROM; call only when a blocking write of
 *  ~40 ms is acceptable (idle). */
void faultlog_service(void);

/** Number of entries, 0..FAULTLOG_SIZE. */
uint8_t faultlog_count(void);

/** Entry i, 0 — the newest. NULL if i >= faultlog_count(). */
const faultlog_entry_t *faultlog_get(uint8_t i);

/** Delete all entries. */
void faultlog_clear(void);

#endif
