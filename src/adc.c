/*
 * adc.c — interrupt-driven ADC scanning the channels.
 *
 * ADMUX: REFS0 = 1 — AVCC reference. The AREF pin is connected only to
 *   C53 100 nF on the board, there is no external reference. The internal
 *   1.1 V might suit the detectors better (small voltages), but it cannot be
 *   chosen without knowing R32/R33/R36/R37 — a decision after measurements.
 * ADCSRA: prescaler 128 -> 16 MHz / 128 = 125 kHz ADC clock (datasheet:
 *   50–200 kHz for full 10-bit accuracy). One conversion is
 *   13 clocks = 104 us.
 * DIDR0: digital input buffers of PC0..PC3 disabled — less current
 *   and noise on the analogue inputs.
 * Source impedance: A2 — 5 kOhm (10k || 10k), A3 — 8 kOhm (39k || 10k),
 *   below the 10 kOhm recommended by the datasheet.
 */
#include "adc.h"
#include "pins.h"

#include <avr/interrupt.h>
#include <avr/io.h>
#include <util/atomic.h>

#define ADC_MUX_MASK   0x0Fu

static volatile uint16_t s_sum[ADC_CHANNELS];   /* published sums */
static uint16_t s_acc;                          /* ISR only */
static uint8_t  s_count;                        /* ISR only */
static uint8_t  s_ch;                           /* ISR only */
static volatile uint8_t s_seq;                  /* completed channel cycles */

void adc_init(void)
{
    DIDR0  = _BV(ADC0D) | _BV(ADC1D) | _BV(ADC2D) | _BV(ADC3D);
    ADMUX  = _BV(REFS0) | (PIN_ADC_VREV_CH & ADC_MUX_MASK);
    s_ch   = PIN_ADC_VREV_CH;
    ADCSRA = _BV(ADEN) | _BV(ADIE) | _BV(ADIF) |
             _BV(ADPS2) | _BV(ADPS1) | _BV(ADPS0);
    ADCSRA |= _BV(ADSC);   /* first conversion; the ISR starts the rest */
}

uint16_t adc_sum(uint8_t ch)
{
    if (ch >= ADC_CHANNELS) {
        return 0;
    }
    uint16_t v;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        v = s_sum[ch];
    }
    return v;
}

uint8_t adc_seq(void)
{
    return s_seq;                /* a single byte — atomic read */
}

uint16_t adc_pin_mv(uint8_t ch)
{
    uint32_t sum = adc_sum(ch);
    return (uint16_t)((sum * ADC_VREF_MV + (ADC_OVERSAMPLE * ADC_FULL_SCALE) / 2u) /
                      (ADC_OVERSAMPLE * ADC_FULL_SCALE));
}

ISR(ADC_vect)
{
    s_acc += ADC;
    if (++s_count >= ADC_OVERSAMPLE) {
        s_sum[s_ch] = s_acc;
        s_acc   = 0;
        s_count = 0;
        s_ch    = (uint8_t)((s_ch + 1u) % ADC_CHANNELS);
        if (s_ch == 0u) {
            s_seq++;
        }
        /* A channel change takes effect from the next start — it is done
         * before setting ADSC, so channels never mix. */
        ADMUX = (uint8_t)((ADMUX & (uint8_t)~ADC_MUX_MASK) | s_ch);
    }
    ADCSRA |= _BV(ADSC);
}
