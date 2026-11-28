/*
 * adc.h — background measurement of four analogue inputs.
 *
 * Channels (pins.h): ADC0 Vrev, ADC1 Vfwd, ADC2 Band, ADC3 supply.
 * The ADC is interrupt-driven: channels are scanned in turn, ADC_OVERSAMPLE
 * samples are accumulated per channel and their sum is published —
 * the main loop never waits for a conversion.
 */
#ifndef ADC_H
#define ADC_H

#include <stdint.h>

#define ADC_CHANNELS     4u
/** Samples per channel per averaging cycle. 16 * 104 us * 4 channels =
 *  6.7 ms per full cycle; the sum 16 * 1023 = 16368 fits in uint16_t. */
#define ADC_OVERSAMPLE   16u
#define ADC_FULL_SCALE   1023u
/** AVCC reference (= +5V via L10), mV. Nominal before calibration:
 *  the exact value goes into the calib coefficients. */
#define ADC_VREF_MV      5000u

void adc_init(void);

/** Sum of the last ADC_OVERSAMPLE samples of channel ch (0..ADC_CHANNELS-1),
 *  0..16368. 0 for ch out of range. */
uint16_t adc_sum(uint8_t ch);

/** Number of the last completed cycle over all channels (wraps,
 *  ~150 times a second): new values are available when it has
 *  changed. */
uint8_t adc_seq(void);

/** Nominal voltage at the MCU pin, mV (no dividers). */
uint16_t adc_pin_mv(uint8_t ch);

#endif
