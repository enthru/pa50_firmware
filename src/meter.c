/*
 * meter.c — converting detector voltages into power and SWR.
 *
 * SWR = (Af + Ar) / (Af - Ar), where A are the amplitudes (√P) of the forward
 * and reflected waves: the calibration curve is shared by both detectors (the
 * bridge is symmetric), so converting voltages to amplitudes is enough.
 *
 * Smoothing: exponential, weight of a new value 1/METER_EMA_DIV per ADC
 * cycle (~6.7 ms): time constant ≈ 8 × 6.7 ≈ 50 ms — the digits on screen
 * do not jitter, and the response to a CW key stays lively.
 * Values are kept with 4 fractional bits so small steps are not lost.
 */
#include "meter.h"
#include "adc.h"
#include "band.h"
#include "calib.h"
#include "freq.h"
#include "pins.h"
#include "rf_switch.h"

#define METER_EMA_DIV     8u
#define METER_FRAC_BITS   4u
/** ADC cycle: 4 channels × 16 samples × 104 us ≈ 6.7 ms. */
#define METER_ADC_CYCLE_US   6656UL
/** Ring of smoothed forward values over a transmission: its depth must
 *  cover METER_TXCAP_BEFORE_END_MS. */
#define METER_TXCAP_RING     32u
#define METER_TXCAP_BACK     ((METER_TXCAP_BEFORE_END_MS * 1000UL + METER_ADC_CYCLE_US - 1u) / METER_ADC_CYCLE_US)
#define METER_TXCAP_MIN_CYCLES ((METER_TXCAP_MIN_MS * 1000UL) / METER_ADC_CYCLE_US)
_Static_assert(METER_TXCAP_BACK < METER_TXCAP_RING, "ring shorter than the calibration window");
/** In bypass a carrier is considered present at Vf not below this, mV
 *  (= minimum calibration point CALIB_MIN_POINT_MV). */
#define METER_CARRIER_MIN_MV  30u

static uint8_t  s_seq;
static lpf_t    s_lpf;
static band_t   s_band;                            /* for hysteresis in bypass */
static uint16_t s_txcap[METER_TXCAP_RING];
static uint8_t  s_txcap_idx;
static uint16_t s_txcap_cycles;                    /* ADC cycles in the current transmission */
static bool     s_was_tx;                         /* carrier present in the previous cycle */
static bool     s_last_valid;
static uint16_t s_last_mv;
static lpf_t    s_last_lpf;
static uint16_t s_fwd_mv_fast, s_rev_mv_fast;
static uint32_t s_fwd_ema, s_rev_ema, s_sup_ema;   /* mV << METER_FRAC_BITS */

static void track_tx_capture(void);

static uint32_t ema(uint32_t acc, uint16_t x)
{
    uint32_t xs = (uint32_t)x << METER_FRAC_BITS;
    return acc - acc / METER_EMA_DIV + xs / METER_EMA_DIV;
}

static uint16_t ema_value(uint32_t acc)
{
    return (uint16_t)((acc + (1u << (METER_FRAC_BITS - 1u))) >> METER_FRAC_BITS);
}

void meter_init(lpf_t initial_lpf)
{
    s_seq = adc_seq();
    s_lpf = initial_lpf;
}

lpf_t meter_lpf(void)
{
    return s_lpf;
}

/** Choice of calibration curve (see meter_lpf()). */
static void update_lpf(void)
{
    rfs_state_t st = rf_switch_state();
    if (st == RFS_TX || st == RFS_HANG || st == RFS_BIAS) {
        lpf_t l = band_lpf(rf_switch_band());
        if (l != LPF_NONE) {
            s_lpf = l;
        }
        return;
    }
    uint32_t hz;
    (void)freq_read(&hz);
    if (hz == 0u) {
        return;
    }
    uint32_t khz = hz / 1000u;
    s_band = band_from_khz((khz > UINT16_MAX) ? UINT16_MAX : (uint16_t)khz, s_band);
    lpf_t l = band_lpf(s_band);
    if (l != LPF_NONE) {
        s_lpf = l;
    }
}

void meter_service(void)
{
    /* The curve is chosen on every pass, not only with new ADC data:
     * otherwise the first up to 6.7 ms of a transmission would use the previous LPF's curve. */
    update_lpf();
    uint8_t seq = adc_seq();
    if (seq == s_seq) {
        return;
    }
    s_seq = seq;
    s_fwd_mv_fast = calib_adc_mv(adc_sum(PIN_ADC_VFWD_CH));
    s_rev_mv_fast = calib_adc_mv(adc_sum(PIN_ADC_VREV_CH));
    uint16_t sup  = calib_adc_mv(adc_sum(PIN_ADC_VSUP_CH));
    s_fwd_ema = ema(s_fwd_ema, s_fwd_mv_fast);
    s_rev_ema = ema(s_rev_ema, s_rev_mv_fast);
    s_sup_ema = (s_sup_ema == 0u) ? ((uint32_t)sup << METER_FRAC_BITS) : ema(s_sup_ema, sup);
    track_tx_capture();
}

/** Remember the forward voltage over a transmission (see meter_last_tx). */
static void track_tx_capture(void)
{
    /* A carrier is present: transmitting through the amplifier, or (in bypass,
     * including meter mode) a solid signal on the bridge. The frequency
     * measurement before TX also runs in bypass, so one carrier — one record. */
    bool carrier = (rf_switch_state() == RFS_TX) ||
                   (s_fwd_mv_fast >= METER_CARRIER_MIN_MV);
    if (carrier) {
        if (!s_was_tx) {
            s_txcap_cycles = 0;
        }
        s_txcap_idx = (uint8_t)((s_txcap_idx + 1u) % METER_TXCAP_RING);
        s_txcap[s_txcap_idx] = meter_fwd_mv();
        if (s_txcap_cycles < UINT16_MAX) {
            s_txcap_cycles++;
        }
    } else if (s_was_tx && s_txcap_cycles >= METER_TXCAP_MIN_CYCLES) {
        uint8_t back = (uint8_t)((s_txcap_idx + METER_TXCAP_RING - METER_TXCAP_BACK) % METER_TXCAP_RING);
        s_last_mv = s_txcap[back];
        s_last_lpf = s_lpf;
        s_last_valid = true;
    }
    s_was_tx = carrier;
}

bool meter_last_tx(uint16_t *mv, lpf_t *lpf)
{
    *mv = s_last_mv;
    *lpf = s_last_lpf;
    return s_last_valid;
}

uint16_t meter_swr_from_amplitudes(uint16_t fwd, uint16_t rev)
{
    if (rev >= fwd) {
        return METER_SWR_MAX_X100;
    }
    uint32_t swr = ((uint32_t)fwd + rev) * 100u / ((uint32_t)fwd - rev);
    return (swr > METER_SWR_MAX_X100) ? METER_SWR_MAX_X100 : (uint16_t)swr;
}

uint32_t meter_fwd_mw_fast(void)   { return calib_power_mw(s_lpf, s_fwd_mv_fast); }
uint16_t meter_swr_x100_fast(void)
{
    return meter_swr_from_amplitudes(calib_amplitude(s_lpf, s_fwd_mv_fast),
                                     calib_amplitude(s_lpf, s_rev_mv_fast));
}

uint16_t meter_fwd_mv(void)        { return ema_value(s_fwd_ema); }
uint16_t meter_rev_mv(void)        { return ema_value(s_rev_ema); }
uint32_t meter_fwd_mw(void)        { return calib_power_mw(s_lpf, meter_fwd_mv()); }
uint32_t meter_rev_mw(void)        { return calib_power_mw(s_lpf, meter_rev_mv()); }
uint16_t meter_swr_x100(void)
{
    return meter_swr_from_amplitudes(calib_amplitude(s_lpf, meter_fwd_mv()),
                                     calib_amplitude(s_lpf, meter_rev_mv()));
}
uint16_t meter_supply_pin_mv(void) { return ema_value(s_sup_ema); }
uint16_t meter_supply_mv(void)     { return calib_supply_mv(meter_supply_pin_mv()); }
