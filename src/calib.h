/*
 * calib.h — calibration data: power detector curve, ADC reference
 * voltage, supply divider ratio. Stored in EEPROM with a CRC.
 *
 * Detectors: TR1 (BN43-202) -> D16 -> A1 (forward), D17 -> A0 (reflected).
 * The bridge is symmetric (confirmed by the owner), so one "detector
 * voltage -> power" curve is used for both channels.
 * There are four curves, one per LPF (owner's decision): the sensitivity of
 * the bridge and detectors depends on frequency.
 */
#ifndef CALIB_H
#define CALIB_H

#include "lpf.h"

#include <stdbool.h>
#include <stdint.h>

/** Maximum power curve points per LPF. 8 points is plenty: the detector
 *  is smooth, between points the amplitude (√P) is interpolated linearly. */
#define CALIB_MAX_POINTS   8u
/** Number of curves = number of LPFs (lpf_t without LPF_NONE). */
#define CALIB_CURVES       (LPF_COUNT - 1u)

typedef struct {
    uint16_t mv;    /* detector voltage at the MCU pin, mV */
    uint16_t dw;    /* power, 0.1 W */
} calib_point_t;

typedef struct {
    uint8_t       n_points;       /* 0 — curve not calibrated */
    calib_point_t points[CALIB_MAX_POINTS];   /* ascending mv */
} calib_curve_t;

typedef struct {
    uint16_t      vref_mv;        /* actual AVCC (ADC reference), mV */
    uint16_t      vsup_div_x1000; /* supply divider ratio × 1000 */
    calib_curve_t curve[CALIB_CURVES];   /* index = lpf - 1 */
} calib_t;

/** Load from EEPROM (or the nominal defaults, empty curves). */
void calib_init(void);

const calib_t *calib_get(void);

/** true if the curve of filter lpf has at least one point. */
bool calib_power_valid(lpf_t lpf);

/**
 * Add/replace a point on the curve of filter lpf: detector voltage mv
 * corresponds to power dw. A point with a close voltage (±2%) is replaced.
 * @return false if mv is too low (below the detector threshold) or the
 *         table is full. Changes are in RAM; calib_save() writes EEPROM.
 */
bool calib_add_point(lpf_t lpf, uint16_t mv, uint16_t dw);

/** Delete all points of the curve of filter lpf (in RAM); LPF_NONE — all curves. */
void calib_clear_points(lpf_t lpf);

/** Set the ADC reference from an actual AVCC measurement, mV. */
bool calib_set_vref(uint16_t avcc_mv);

/**
 * Set the supply divider ratio: actual +13.8V (by multimeter) at the
 * current voltage on pin A3.
 */
bool calib_set_supply(uint16_t actual_mv, uint16_t pin_mv);

/** Write to EEPROM (blocks while the changed bytes are written). */
void calib_save(void);

/** Nominal defaults (in RAM). */
void calib_defaults(void);

/**
 * Amplitude from detector voltage, in 1/16 √mW (power = amplitude²/256).
 * Linear interpolation in amplitude between points (the detector is
 * proportional to RF voltage, i.e. √P); below the first point — along the
 * first segment towards zero (diode threshold); above the last — the last
 * segment extended. 0 without calibration.
 */
uint16_t calib_amplitude(lpf_t lpf, uint16_t mv);

/** Power from detector voltage, mW. */
uint32_t calib_power_mw(lpf_t lpf, uint16_t mv);

/** Voltage at the ADC pin, mV, from a sum of ADC_OVERSAMPLE samples
 *  using the calibrated reference. */
uint16_t calib_adc_mv(uint16_t adc_sum);

/** Supply voltage +13.8V, mV, from the voltage on pin A3. */
uint16_t calib_supply_mv(uint16_t pin_mv);

#endif
