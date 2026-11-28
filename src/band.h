/*
 * band.h — table of amateur bands and LPF selection by frequency.
 *
 * Pure logic with no hardware access (tested on a PC: tests/test_band.c).
 * LPF relays: RELAY1 15–10 m, RELAY2 30–17 m, RELAY3 40 m (and 60 m), RELAY4 80 m
 * (see lpf_t in lpf.h). The table is the owner's choice.
 */
#ifndef BAND_H
#define BAND_H

#include "lpf.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BAND_NONE = 0,   /* outside the 160–10 m amateur bands: bypass only */
    BAND_160M,       /* TEMPORARILY through the 80 m filter — see band.c */
    BAND_80M,
    BAND_60M,
    BAND_40M,
    BAND_30M,
    BAND_20M,
    BAND_17M,
    BAND_15M,
    BAND_12M,
    BAND_10M,
    BAND_COUNT
} band_t;

/** Tolerance for measurement error at the edges of each band, kHz.
 *  The 2 ms short counter window has an 8 kHz step; 10 kHz covers it,
 *  and the filter does not care whether it is 6.995 or 7.000 MHz. */
#define BAND_EDGE_TOL_KHZ     10u
/** Hysteresis: while the frequency stays within the current band ± this
 *  value, the band does not change (agreed: 20 kHz). */
#define BAND_HYSTERESIS_KHZ   20u

/**
 * Determine the band from a frequency.
 * @param khz     measured frequency, kHz.
 * @param current current band (for hysteresis), BAND_NONE if none.
 * @return the band, or BAND_NONE if the frequency is not in the table.
 */
band_t band_from_khz(uint16_t khz, band_t current);

/** Agreement tolerance between adjacent measurement windows, per mille. A
 *  steady transceiver carrier agrees within one counter step (8 kHz in 2 ms,
 *  i.e. 0.03% at 28 MHz, 0.4% at 1.8 MHz); counting that fails on a weak
 *  signal (missed periods) scatters by factors. 1% passes the former and rejects the latter. */
#define BAND_AGREE_PERMILLE   10u

/**
 * Do two frequency readings agree (to confirm a band)?
 * Condition: |a - b| ≤ max(a, b) · BAND_AGREE_PERMILLE / 1000, but not less
 * than the counter step BAND_EDGE_TOL_KHZ (at low frequencies 1% is below one step).
 */
bool band_khz_agree(uint16_t a_khz, uint16_t b_khz);

/** LPF for a band; LPF_NONE for BAND_NONE and invalid values. */
lpf_t band_lpf(band_t band);

/** Short band name ("40m"), in RAM; "--" for BAND_NONE. */
const char *band_name(band_t band);

#endif
