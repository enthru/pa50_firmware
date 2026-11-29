/*
 * protect.c — protection thresholds and fan control.
 *
 * All thresholds are here, in one place. Values were agreed with the
 * owner and are refined by measurements.
 */
#include "protect.h"
#include "band.h"
#include "calib.h"
#include "config.h"
#include "freq.h"
#include "ds18b20.h"
#include "meter.h"
#include "pins.h"
#include "rf_switch.h"
#include "timebase.h"

/* ---- Temperature (DS18B20 on the heatsink), 0.1 °C ---------------------- */
#define TEMP_FAN_ON_X10        400   /* 40.0 °C — fan on */
#define TEMP_FAN_OFF_X10       350   /* 35.0 °C — fan off (5 °C hysteresis) */
#define TEMP_TRIP_X10          700   /* 70.0 °C — bypass */
#define TEMP_RESET_X10         550   /* 55.0 °C — overheating can be cleared below this */
/** Consecutive failed DS18B20 polls that count as a sensor failure.
 *  One poll per 1 s (ds18b20.c) — 3 s without data. Without the sensor there
 *  is no overheating protection, so a failure inhibits TX. */
#define TEMP_SENSOR_FAIL_COUNT 3u

/* ---- Supply +13.8V ------------------------------------------------------- */
#define SUPPLY_MIN_MV          11000u
#define SUPPLY_MAX_MV          15500u
/** Going out of range must last longer than this, ms: the voltage sags on
 *  the wiring during TX, short dips are not a fault. */
#define SUPPLY_DEBOUNCE_MS     200u

/* ---- SWR and power (only in TX/HANG and with calibrated power) ----------- */
/** SWR ≥ the menu limit (1.5 / 2.0 / 2.5, config_swr_limit_x100()) at
 *  P ≥ 5 W. Below 5 W the amplitude ratio near the detector threshold is too
 *  inaccurate for a 1.5 limit. Forward power > the menu limit (50 / 60 W,
 *  config_power_limit_mw()) — bypass. */
#define RF_SWR_EVAL_POWER_MW   5000UL
/** How long a violation must last, ms. SWR — 30 ms: there are short spikes
 *  on the key edge and when relays switch, and the stage survives 30 ms of
 *  bad load. Power — 100 ms: SSB peaks are shorter. Counted in ADC cycles
 *  (~7 ms), so the actual time is up to one cycle longer. */
#define RF_SWR_DEBOUNCE_MS     30u
/** LPF check while transmitting: the frequency over the long window (100 ms)
 *  must belong to the selected LPF. The SWR protection does not catch this:
 *  with a wrong filter the bridge after it sees little power. Trips only if
 *  RF_BAND_MISMATCH_WINDOWS consecutive long windows gave THE SAME foreign
 *  band: a real filter selection error gives a steady frequency, while
 *  counting that fails on weak drive gives a random one (a false trip on a
 *  single window was seen on the board). Windows outside the table (BAND_NONE)
 *  and windows not filled by a steady carrier are skipped. */
#define RF_BAND_CHECK_AFTER_MS    150u
#define RF_BAND_MISMATCH_WINDOWS  2u
/** Short window the long one is compared with (see check_band), ms:
 *  4 kHz resolution, within the BAND_EDGE_TOL_KHZ agreement floor. */
#define RF_BAND_SHORT_MS          4u
#define RF_POWER_DEBOUNCE_MS   100u

/* ---- Fan ------------------------------------------------------------------ */
/** After a transmission the fan keeps running this long, ms: the heatsink is hot. */
#define FAN_AFTER_TX_MS        30000UL

static uint8_t  s_errors;
static bool     s_enabled = true;
static uint16_t s_supply_mv;
static int16_t  s_t_x10;
static bool     s_t_valid;
static uint8_t  s_t_fail;
static bool     s_fan_temp;          /* fan by temperature (with hysteresis) */
static uint32_t s_last_tx_ms;
static bool     s_ever_tx;
static uint32_t s_supply_bad_t0;
static bool     s_supply_bad;
static uint8_t  s_ds_seq;            /* last processed DS18B20 poll */
static bool     s_swr_bad, s_pwr_bad;
static uint32_t s_swr_bad_t0, s_pwr_bad_t0;
static band_t   s_mismatch_band;     /* foreign band in the previous window */
static uint8_t  s_mismatch_count;
static uint8_t  s_freq_seq;          /* last processed long window */
static uint32_t s_amp_on_t0;
static bool     s_amp_was_on;
static prot_snapshot_t s_snap;

void protect_init(void)
{
    s_errors = 0;
    s_ds_seq = ds18b20_seq();
    pins_fan_set(false);
}

static void trip(uint8_t err)
{
    if (!s_enabled) {
        return;
    }
    if ((s_errors & err) == 0u) {
        uint32_t hz;
        (void)freq_read(&hz);
        uint32_t dw = (meter_fwd_mw_fast() + 50u) / 100u;
        s_snap.p_dw = (dw > UINT16_MAX) ? UINT16_MAX : (uint16_t)dw;
        s_snap.swr_x100 = meter_swr_x100_fast();
        s_snap.khz = (hz / 1000u > UINT16_MAX) ? 0u : (uint16_t)(hz / 1000u);
        s_snap.t_x10 = s_t_x10;
        s_errors |= err;
        rf_switch_inhibit_set(RFS_INHIBIT_PROTECT);
    }
}

static void check_temperature(void)
{
    uint8_t seq = ds18b20_seq();
    if (seq == s_ds_seq) {
        return;                       /* no new poll */
    }
    s_ds_seq = seq;

    int16_t t;
    if (ds18b20_get(&t) == DS18B20_OK) {
        s_t_x10 = t;
        s_t_valid = true;
        s_t_fail = 0;
    } else if (s_t_fail < TEMP_SENSOR_FAIL_COUNT) {
        s_t_fail++;
    }
    if (s_t_fail >= TEMP_SENSOR_FAIL_COUNT) {
        s_t_valid = false;
        trip(PROT_TEMP_SENSOR);
    }
    if (s_t_valid) {
        if (s_t_x10 >= TEMP_TRIP_X10) {
            trip(PROT_OVERTEMP);
        }
        if (s_t_x10 >= TEMP_FAN_ON_X10) {
            s_fan_temp = true;
        } else if (s_t_x10 <= TEMP_FAN_OFF_X10) {
            s_fan_temp = false;
        }
    }
}

/** A violation lasting longer than debounce_ms trips. */
static bool persists(bool bad, bool *flag, uint32_t *t0, uint16_t debounce_ms)
{
    if (!bad) {
        *flag = false;
        return false;
    }
    if (!*flag) {
        *flag = true;
        *t0 = timebase_ms();
        return false;
    }
    return timebase_elapsed(*t0, debounce_ms);
}

static void check_supply(void)
{
    s_supply_mv = meter_supply_mv();
    bool bad = (s_supply_mv < SUPPLY_MIN_MV) || (s_supply_mv > SUPPLY_MAX_MV);
    if (persists(bad, &s_supply_bad, &s_supply_bad_t0, SUPPLY_DEBOUNCE_MS)) {
        trip(s_supply_mv < SUPPLY_MIN_MV ? PROT_SUPPLY_LOW : PROT_SUPPLY_HIGH);
    }
}

/** The input frequency must match the selected LPF (TX only:
 *  there is no signal in HANG). */
static void check_band(rfs_state_t st)
{
    /* The value and its window number must belong together: a window
     * completing between the two reads would be judged twice (once under the
     * old number, once under the new), and two windows trip. */
    uint8_t seq;
    uint32_t hz;
    do {
        seq = freq_long_seq();
        (void)freq_read(&hz);
    } while (seq != freq_long_seq());
    bool fresh = (seq != s_freq_seq);
    s_freq_seq = seq;
    if (st != RFS_TX || !timebase_elapsed(s_amp_on_t0, RF_BAND_CHECK_AFTER_MS)) {
        s_mismatch_count = 0;
        return;
    }
    if (!fresh) {
        return;                       /* one decision per long window */
    }
    uint32_t khz = hz / 1000u;
    uint16_t k = (khz > UINT16_MAX) ? UINT16_MAX : (uint16_t)khz;
    /* Judge only windows filled by a steady carrier. With PTT held and a
     * keyed signal (CW, pauses in SSB) the window holds RF only part of the
     * time and reads f × duty: 40 m at ~50 % reads as 80 m, and repeats
     * often enough to trip. Such a window disagrees with the last few ms;
     * a real filter error (steady carrier on another band) agrees. */
    uint32_t sh = freq_window_hz(RF_BAND_SHORT_MS) / 1000u;
    if (!band_khz_agree(k, (sh > UINT16_MAX) ? UINT16_MAX : (uint16_t)sh)) {
        return;
    }
    band_t b = band_from_khz(k, rf_switch_band());
    if (b == BAND_NONE) {
        return;                       /* count unreliable — no verdict */
    }
    if (band_lpf(b) == band_lpf(rf_switch_band())) {
        s_mismatch_count = 0;
        return;
    }
    s_mismatch_count = (b == s_mismatch_band) ? (uint8_t)(s_mismatch_count + 1u) : 1u;
    s_mismatch_band = b;
    if (s_mismatch_count >= RF_BAND_MISMATCH_WINDOWS) {
        trip(PROT_BAND);
    }
}

/** SWR and power — only while the PA runs and calibration exists. */
static void check_rf(void)
{
    rfs_state_t st = rf_switch_state();
    bool amp_on = (st == RFS_TX || st == RFS_HANG);
    if (amp_on && !s_amp_was_on) {
        s_amp_on_t0 = timebase_ms();
    }
    s_amp_was_on = amp_on;
    check_band(st);
    uint32_t txto = config_tx_timeout_ms();
    if (amp_on && txto != 0u && timebase_elapsed(s_amp_on_t0, txto)) {
        trip(PROT_TX_TIMEOUT);
    }
    if (!amp_on || !calib_power_valid(meter_lpf())) {
        s_swr_bad = false;
        s_pwr_bad = false;
        return;
    }
    uint32_t p = meter_fwd_mw_fast();
    uint16_t swr = meter_swr_x100_fast();
    bool swr_bad = (p >= RF_SWR_EVAL_POWER_MW && swr >= config_swr_limit_x100());
    if (persists(swr_bad, &s_swr_bad, &s_swr_bad_t0, RF_SWR_DEBOUNCE_MS)) {
        trip(PROT_SWR);
    }
    if (persists(p > config_power_limit_mw(), &s_pwr_bad, &s_pwr_bad_t0, RF_POWER_DEBOUNCE_MS)) {
        trip(PROT_OVERPOWER);
    }
}

static void service_fan(void)
{
    rfs_state_t st = rf_switch_state();
    bool tx = (st == RFS_TX || st == RFS_HANG || st == RFS_BIAS);
    if (tx) {
        s_last_tx_ms = timebase_ms();
        s_ever_tx = true;
    }
    bool after_tx = s_ever_tx && !timebase_elapsed(s_last_tx_ms, FAN_AFTER_TX_MS);
    /* Sensor not answering — temperature unknown, fan on. */
    bool on = tx || after_tx || s_fan_temp || !s_t_valid;
    pins_fan_set(on);
}

void protect_service(void)
{
    check_temperature();
    check_supply();
    check_rf();
    service_fan();
}

bool protect_reset(void)
{
    uint8_t keep = 0;
    if ((s_errors & PROT_OVERTEMP) && (!s_t_valid || s_t_x10 >= TEMP_RESET_X10)) {
        keep |= PROT_OVERTEMP;
    }
    if ((s_errors & PROT_TEMP_SENSOR) && !s_t_valid) {
        keep |= PROT_TEMP_SENSOR;
    }
    if (s_supply_bad) {
        keep |= (uint8_t)(s_errors & (PROT_SUPPLY_LOW | PROT_SUPPLY_HIGH));
    }
    s_errors = keep;
    if (s_errors == 0u) {
        rf_switch_inhibit_clear(RFS_INHIBIT_PROTECT);
    }
    return s_errors == 0u;
}

void protect_set_enabled(bool enabled)
{
    s_enabled = enabled;
    if (!enabled) {
        s_errors = 0;
        rf_switch_inhibit_clear(RFS_INHIBIT_PROTECT);
    }
}

const prot_snapshot_t *protect_snapshot(void)
{
    return &s_snap;
}

uint8_t protect_errors(void)
{
    return s_errors;
}

uint16_t protect_supply_mv(void)
{
    return s_supply_mv;
}

bool protect_temp_x10(int16_t *t_x10)
{
    *t_x10 = s_t_x10;
    return s_t_valid;
}
