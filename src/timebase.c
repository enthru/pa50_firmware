/*
 * timebase.c — 1 kHz system tick on Timer0.
 *
 * Maths: F_CPU 16 MHz / prescaler 64 = 250 kHz; CTC mode (WGM01),
 * TOP = OCR0A = 249 -> 250 timer clocks = exactly 1.000 ms.
 * 64 is the smallest prescaler for which a 1 ms period fits the
 * 8-bit counter (/8 would need 2000 clocks).
 *
 * The ISR only increments the counter and ticks the buzzer (pin toggling
 * for a passive buzzer), no other logic.
 */
#include "timebase.h"
#include "buzzer.h"

#include <avr/interrupt.h>
#include <avr/io.h>
#include <util/atomic.h>

#define TIMEBASE_PRESCALER   64u
#define TIMEBASE_TICK_HZ     1000u
#define TIMEBASE_OCR_TOP     ((F_CPU / TIMEBASE_PRESCALER / TIMEBASE_TICK_HZ) - 1u)

#if (TIMEBASE_OCR_TOP > 255u) || ((F_CPU % (TIMEBASE_PRESCALER * TIMEBASE_TICK_HZ)) != 0u)
#error "Timer0: a 1 ms tick cannot be made exactly at this F_CPU"
#endif

static volatile uint32_t s_ms;

void timebase_init(void)
{
    TCCR0A = _BV(WGM01);                 /* CTC, TOP = OCR0A, OC0x pins disconnected */
    TCCR0B = _BV(CS01) | _BV(CS00);      /* clk/64 */
    OCR0A  = (uint8_t)TIMEBASE_OCR_TOP;
    TCNT0  = 0;
    TIFR0  = _BV(OCF0A);                 /* clear the flag if already set */
    TIMSK0 = _BV(OCIE0A);
}

uint32_t timebase_ms(void)
{
    uint32_t v;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {  /* 32 bits take 4 reads */
        v = s_ms;
    }
    return v;
}

bool timebase_elapsed(uint32_t t0_ms, uint32_t interval_ms)
{
    return (uint32_t)(timebase_ms() - t0_ms) >= interval_ms;
}

ISR(TIMER0_COMPA_vect)
{
    s_ms++;
    buzzer_tick_isr();
}
