/*
 * rf_switch.h — RX/TX state machine and LPF selection.
 *
 * Circuit: PD2/INT0 — TX request (PTT_IN via R50 and RF detector Q11, active
 * low); PD4 — TX (Q14 -> RELAY5 bypass/amplifier, Q10 -> Q12 -> U1 +8V
 * bias, TX LED); PD6/PD7/PB0/PB1 — RELAY1..RELAY4 (LPF).
 * The frequency for band selection comes from freq.c (short window).
 *
 * Rules:
 *  - TX is keyed only with a selected LPF that matches the measured frequency;
 *  - LPF relays switch only while D4 = 0;
 *  - outside the 160–10 m bands — bypass, TX is not keyed;
 *  - after the request goes away TX is held for config_hang_ms().
 */
#ifndef RF_SWITCH_H
#define RF_SWITCH_H

#include "band.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RFS_RX = 0,      /* bypass, waiting for a request; LPF left from the last band */
    RFS_MEASURE,     /* request present, D4 = 0, measuring with the short window */
    RFS_LPF_SETTLE,  /* LPF relay switched, waiting for the contacts to settle */
    RFS_TX,          /* D4 = 1, request present */
    RFS_HANG,        /* D4 = 1, no request, hang time running */
    RFS_NO_BAND,     /* request present, but frequency outside the bands / unknown */
    RFS_INHIBIT,     /* TX inhibited (protection, menu, ...) */
    RFS_BIAS,        /* bias adjust: D4 = 1 with no input signal */
    RFS_STATE_COUNT
} rfs_state_t;

/** TX inhibit reasons (bit mask, several at once are possible). */
#define RFS_INHIBIT_PROTECT  0x01u   /* a protection tripped (protect.c) */
#define RFS_INHIBIT_MENU     0x02u   /* the menu is open (ui) */
#define RFS_INHIBIT_METER    0x04u   /* power meter mode: permanent
                                        bypass, bridge TR1 measures the
                                        transceiver's power and SWR (it sits after RELAY5) */

/** Below this forward voltage the counter misses periods (weak signal):
 *  measured on 10 m, steady carrier — exact at ≥ 99 mV (0.4 W), fails at
 *  84 mV, no count below ~70 mV. Used by the display only; the band decision
 *  relies on agreeing readings instead (rf_switch.c, RFS_MEAS_CONFIRM). */
#define RFS_MIN_VF_MV  95u

/** Initial setup: D4 = 0, LPF for start_band (the last one from EEPROM),
 *  INT0 on the falling edge. Call after freq_init() and before sei(). */
void rf_switch_init(band_t start_band);

/** State machine step. Call on every main loop pass; the reaction time
 *  to a TX request depends on how often it is called. */
void rf_switch_service(void);

/** Set/clear inhibit reasons. Setting turns TX off immediately
 *  (inside the call), clearing returns to RX once the request is gone. */
void rf_switch_inhibit_set(uint8_t mask);
void rf_switch_inhibit_clear(uint8_t mask);

rfs_state_t rf_switch_state(void);
/** Band the LPF is currently selected for (BAND_NONE — no LPF selected). */
band_t rf_switch_band(void);
/** Frequency of the last measurement window (the decision was based on it), kHz. */
uint16_t rf_switch_last_khz(void);
/** Forward voltage in the last measurement window, mV (log). */
uint16_t rf_switch_last_vf_mv(void);
/** true if a blocking operation of a few ms is acceptable now
 *  (DS18B20 poll, EEPROM write): the state machine is not measuring frequency
 *  before TX or waiting for a relay (the band re-check after HANG runs with
 *  the PA on and tolerates a few ms of delay). In RX such an operation delays the reaction to a
 *  request by at most its duration; in TX — only the moment of leaving HANG. */
bool rf_switch_can_block(void);
/** true if there is no request and the state machine is in RX/INHIBIT (idle). */
bool rf_switch_idle(void);
/**
 * Bias adjust mode: D4 = 1 with no input signal,
 * for at most RFS_BIAS_MAX_MS. Enabled only from idle (RX with no request and
 * no inhibits); the LPF of the current band, or 40 m if none (the PA output
 * must not be left unloaded). Exits on a call with false, timeout,
 * a TX request (RF/PTT) or any inhibit.
 * @return true if the mode is on.
 */
bool rf_switch_bias_mode(bool on);

/** Time left until bias adjust mode ends automatically, ms. */
uint32_t rf_switch_bias_left_ms(void);

/** State name for the log ("RX", "TX", ...). */
const char *rf_switch_state_name(rfs_state_t st);

#endif
