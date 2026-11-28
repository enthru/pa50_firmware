/*
 * protect.h — protections and fan.
 *
 * Circuit: U7 DS18B20 (temperature), divider R56/R57 on A3 (supply),
 * Q8 -> fan. On a trip TX is inhibited with
 * rf_switch_inhibit_set(RFS_INHIBIT_PROTECT); reset — protect_reset()
 * (FN button or UART command).
 *
 * SWR and power (limits from the menu, config.h) are checked only while the PA runs (TX,
 * HANG) and power is calibrated (calib.c). SWR/OVERPOWER are cleared by the
 * button at once: the load state after bypass is unknown, the check
 * repeats on the next transmission.
 */
#ifndef PROTECT_H
#define PROTECT_H

#include <stdbool.h>
#include <stdint.h>

/** Trip causes (bit mask). */
#define PROT_OVERTEMP     0x01u
#define PROT_TEMP_SENSOR  0x02u
#define PROT_SUPPLY_LOW   0x04u
#define PROT_SUPPLY_HIGH  0x08u
#define PROT_SWR          0x10u
#define PROT_OVERPOWER    0x20u
#define PROT_BAND         0x40u   /* input frequency does not match the selected LPF */
#define PROT_TX_TIMEOUT   0x80u   /* PA on continuously longer than the menu TX timeout */

/** Temperature warning (no trip): from this heatsink temperature, 0.1 °C,
 *  the display blinks T and the buzzer beeps; it clears 2 °C lower. */
#define PROT_TEMP_WARN_X10    600
#define PROT_TEMP_WARN_HYST   20

/** Values at the moment of the last trip (for the fault log). */
typedef struct {
    uint16_t p_dw;       /* forward power, 0.1 W (fast value) */
    uint16_t swr_x100;   /* SWR (fast value) */
    uint16_t khz;        /* input frequency, long window, 0 — none */
    int16_t  t_x10;      /* heatsink temperature, 0.1 °C */
} prot_snapshot_t;

void protect_init(void);

/** Step: read sensors, run the fan, check thresholds. Call from the main
 *  loop. A trip inhibits TX immediately, inside the call. */
void protect_service(void);

/** Try to clear latched errors. Overheating clears only after cooling
 *  below the reset threshold. @return true if no errors remain. */
bool protect_reset(void);

/**
 * Enable/disable protections. In power meter mode (amplifier permanently
 * in bypass) protections are not needed — owner's decision. Disabling
 * clears tripped protections; the temperature-controlled fan always works.
 */
void protect_set_enabled(bool enabled);

/** Current mask of tripped protections (0 — normal). */
uint8_t protect_errors(void);

/** Last supply voltage, mV (using the divider calibration). */
uint16_t protect_supply_mv(void);

/** Values captured at the last trip. */
const prot_snapshot_t *protect_snapshot(void);

/** Last temperature, 0.1 °C; false if the sensor does not answer. */
bool protect_temp_x10(int16_t *t_x10);

#endif
