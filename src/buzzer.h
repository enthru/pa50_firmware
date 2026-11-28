/*
 * buzzer.h — buzzer (PB2 -> Q13 2N7002 -> BUZZER, +5V supply).
 *
 * The buzzer on the board is an ACTIVE one (it makes its own tone from a
 * constant level), confirmed on the board. Both drive modes are kept: the
 * hardware test firmware can still try either.
 *   BUZZER_DRIVE_DC   — hold PB2 = 1 (active buzzer; used by the main firmware);
 *   BUZZER_DRIVE_TONE — 500 Hz square wave from the 1 kHz tick (passive buzzer).
 * An active buzzer has a single fixed pitch: melodies are rhythm only.
 */
#ifndef BUZZER_H
#define BUZZER_H

#include <stdint.h>

typedef enum {
    BUZZER_DRIVE_DC = 0,
    BUZZER_DRIVE_TONE
} buzzer_drive_t;

/** Start a beep of duration_ms (1..65535 ms), non-blocking.
 *  A new call interrupts the current beep. */
void buzzer_beep(uint16_t duration_ms, buzzer_drive_t drive);

/** Silence the buzzer immediately. */
void buzzer_off(void);

/** Called only from the system tick ISR (1 kHz): counts the duration
 *  and, in TONE mode, toggles the pin. */
void buzzer_tick_isr(void);

#endif
