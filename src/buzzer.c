/*
 * buzzer.c — non-blocking buzzer beep, timed from the Timer0 tick.
 *
 * Circuit: PB2 -> R30 10k -> gate of Q13 -> BUZZER.
 * Tone frequency = tick rate / 2 = 500 Hz: there is no spare timer for the
 * buzzer (Timer0 is the tick, Timer1 and Timer2 the frequency counter), and
 * OC1B on PB2 is unavailable because Timer1 counts external pulses on T1.
 */
#include "buzzer.h"
#include "pins.h"

#include <util/atomic.h>

static volatile uint16_t s_left_ms;   /* how long to keep sounding */
static volatile uint8_t  s_tone;      /* 1 = square wave, 0 = constant level */

void buzzer_beep(uint16_t duration_ms, buzzer_drive_t drive)
{
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        s_tone    = (drive == BUZZER_DRIVE_TONE) ? 1u : 0u;
        s_left_ms = duration_ms;
        pins_buzzer_set(duration_ms != 0u);
    }
}

void buzzer_off(void)
{
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        s_left_ms = 0;
        pins_buzzer_set(false);
    }
}

void buzzer_tick_isr(void)
{
    if (s_left_ms == 0u) {
        return;
    }
    if (--s_left_ms == 0u) {
        pins_buzzer_set(false);
    } else if (s_tone) {
        pins_buzzer_toggle();
    }
}
