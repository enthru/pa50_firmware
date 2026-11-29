/*
 * freq.c — counting T1 pulses per millisecond.
 *
 * Timer1: external clock on the rising edge of T1 (PD5), TCCR1B CS12..CS10 = 111.
 *   The T1 input is synchronised to the system clock, maximum frequency
 *   < F_CPU / 2.5 = 6.4 MHz (datasheet, "External Clock Source"). At 29.7 MHz
 *   after /16 it is 1.86 MHz, more than a threefold margin.
 * Timer2: CTC, F_CPU / 128 = 125 kHz, OCR2A = 124 -> an interrupt every 1 ms exactly.
 *   The ISR takes the TCNT1 difference from the previous millisecond. At most
 *   1856 pulses arrive per 1 ms (29.7 MHz / 16 / 1000), so a 16-bit
 *   wrapping difference is enough and no Timer1 overflow interrupt is
 *   needed.
 * Sampling instant accuracy: TIMER2_COMPA has a higher priority than the
 *   other interrupts in use; delay comes only from sections with interrupts
 *   disabled (the longest is a 1-Wire slot ~70 us, ds18b20.c). The error of
 *   a single millisecond is up to 7% from this, but it is compensated by the
 *   next one (pulses are not lost, they move to the next window), so the
 *   sum over an N ms window is off by at most 70 us / N ms.
 * U6 is never reset (RESET grounded): the divider remainder between windows
 *   gives at most 1 count of error per window.
 */
#include "freq.h"

#include <avr/interrupt.h>
#include <avr/io.h>
#include <util/atomic.h>

#define FREQ_T2_PRESCALER   128u
#define FREQ_T2_TICK_HZ     1000u
#define FREQ_T2_OCR_TOP     ((F_CPU / FREQ_T2_PRESCALER / FREQ_T2_TICK_HZ) - 1u)
#define FREQ_RING_MASK      (FREQ_RING_MS - 1u)
/** Hertz per count over 1 ms: 16 pulses at the U6 input / 1 ms. */
#define FREQ_HZ_PER_COUNT_MS  (FREQ_PRESCALER_DIV * 1000UL)

#if (FREQ_T2_OCR_TOP > 255u) || ((F_CPU % (FREQ_T2_PRESCALER * FREQ_T2_TICK_HZ)) != 0u)
#error "Timer2: a 1 ms window tick cannot be made exactly at this F_CPU"
#endif
_Static_assert((FREQ_RING_MS & FREQ_RING_MASK) == 0u, "FREQ_RING_MS: power of two");
_Static_assert(FREQ_RING_MS >= FREQ_LONG_MS, "ring shorter than the long window");
_Static_assert(FREQ_RING_MS <= 255u, "window_ms — uint8_t");

static volatile uint16_t s_ring[FREQ_RING_MS];  /* per-millisecond counts */
static volatile uint16_t s_tick;                /* number of the last completed ms */
static volatile uint32_t s_long_sum;            /* sum of the last FREQ_LONG_MS counts */
static volatile uint32_t s_long_result;         /* published long-window sum */
static volatile uint8_t  s_long_new;
static volatile uint8_t  s_long_seq;
static uint16_t s_prev_tcnt;                    /* ISR only */
static uint8_t  s_long_phase;                   /* ISR only */

void freq_init(void)
{
    TCCR1A = 0;
    TCCR1B = _BV(CS12) | _BV(CS11) | _BV(CS10);
    TCNT1  = 0;
    TIMSK1 = 0;

    TCCR2A = _BV(WGM21);
    TCCR2B = _BV(CS22) | _BV(CS20);
    OCR2A  = (uint8_t)FREQ_T2_OCR_TOP;
    TCNT2  = 0;
    TIFR2  = _BV(OCF2A);
    TIMSK2 = _BV(OCIE2A);
}

uint16_t freq_tick(void)
{
    uint16_t t;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        t = s_tick;
    }
    return t;
}

uint32_t freq_window_hz(uint8_t window_ms)
{
    if (window_ms == 0u || window_ms > FREQ_RING_MS) {
        return 0;
    }
    uint32_t sum = 0;
    /* The window is read as a whole with interrupts disabled so the ISR does
     * not shift it halfway. For short windows (a few ms) this takes
     * microseconds; the long value has freq_read() with a ready sum. */
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        uint16_t idx = s_tick;
        for (uint8_t i = 0; i < window_ms; i++) {
            sum += s_ring[(idx - i) & FREQ_RING_MASK];
        }
    }
    return (sum * FREQ_HZ_PER_COUNT_MS) / window_ms;
}

uint8_t freq_long_seq(void)
{
    return s_long_seq;           /* a single byte — atomic read */
}

bool freq_read(uint32_t *hz)
{
    uint32_t sum;
    bool fresh;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        sum   = s_long_result;
        fresh = (s_long_new != 0u);
        s_long_new = 0;
    }
    *hz = (sum * FREQ_HZ_PER_COUNT_MS) / FREQ_LONG_MS;
    return fresh;
}

uint16_t freq_count_ms(uint16_t tick)
{
    uint16_t c;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        c = s_ring[tick & FREQ_RING_MASK];
    }
    return c;
}

ISR(TIMER2_COMPA_vect)
{
    uint16_t now = TCNT1;
    uint16_t counts = (uint16_t)(now - s_prev_tcnt);
    s_prev_tcnt = now;

    uint16_t idx = (uint16_t)(s_tick + 1u);
    uint16_t slot = idx & FREQ_RING_MASK;
    /* Sliding sum of the long window: add the new count, subtract the dropped one. */
    uint16_t old = s_ring[(idx - FREQ_LONG_MS) & FREQ_RING_MASK];
    s_ring[slot] = counts;
    s_long_sum = s_long_sum + counts - old;
    s_tick = idx;

    if (++s_long_phase >= FREQ_LONG_MS) {
        s_long_phase = 0;
        s_long_result = s_long_sum;
        s_long_new = 1;
        s_long_seq++;
    }
}
