/*
 * meter.h — measurements: forward and reflected power, SWR, supply.
 *
 * Each LPF has its own calibration curve (calib.h).
 * Circuit: bridge TR1 (after RELAY5 — measures both in TX and in bypass),
 * detectors D16 -> A1 (forward), D17 -> A0 (reflected), divider R56/R57
 * on A3. Conversion to watts uses the calibration (calib.c).
 *
 * Two kinds of values:
 *  - fast (last ADC cycle, ~7 ms) — for protections;
 *  - smoothed (exponential, ~50 ms) — for the display, UART and calibration.
 */
#ifndef METER_H
#define METER_H

#include "lpf.h"

#include <stdbool.h>
#include <stdint.h>

/** How long before the end of a transmission the calibration value is taken, ms. */
#define METER_TXCAP_BEFORE_END_MS  100u
/** Minimum transmission length for a calibration point, ms. */
#define METER_TXCAP_MIN_MS         300u

/** SWR when reflected power is not less than forward (open/short), × 100. */
#define METER_SWR_MAX_X100   9990u

/** @param initial_lpf calibration curve before the first signal (last LPF). */
void meter_init(lpf_t initial_lpf);

/** LPF whose calibration curve is applied now: in TX — the selected filter,
 *  in bypass — by the input frequency (with no signal — the last one). */
lpf_t meter_lpf(void);

/** Process new ADC data. Call on every loop pass. */
void meter_service(void);

/** Fast values (last ADC cycle). */
uint32_t meter_fwd_mw_fast(void);
uint16_t meter_swr_x100_fast(void);

/** Smoothed values. */
uint32_t meter_fwd_mw(void);
uint32_t meter_rev_mw(void);
uint16_t meter_swr_x100(void);
uint16_t meter_fwd_mv(void);       /* detector voltage, mV (for calibration) */
uint16_t meter_rev_mv(void);
uint16_t meter_supply_mv(void);    /* +13.8V using the divider calibration */
uint16_t meter_supply_pin_mv(void);/* voltage on pin A3 (for calibration) */

/**
 * Forward voltage of the last completed carrier — through the amplifier or
 * in bypass (meter mode), taken METER_TXCAP_BEFORE_END_MS before its end
 * (the flat part, before the drop on release). Needed for calibration:
 * the owner sets the power by a wattmeter and enters it afterwards.
 * @param mv  [out] detector voltage, mV.
 * @param lpf [out] LPF whose curve applied (in TX — the selected filter,
 *            in bypass — by frequency).
 * @return false if there has been no carrier yet or the last one was shorter
 *         METER_TXCAP_MIN_MS.
 */
bool meter_last_tx(uint16_t *mv, lpf_t *lpf);

/** SWR × 100 from forward and reflected amplitudes. */
uint16_t meter_swr_from_amplitudes(uint16_t fwd, uint16_t rev);

#endif
