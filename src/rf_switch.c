/*
 * rf_switch.c — RX/TX state machine.
 *
 * Why measure first and key TX afterwards. The counter measures the frequency
 * at RF_IN, and there is a signal there only while the transceiver transmits.
 * So on every request (RF or PTT appearing) the amplifier stays in bypass
 * (RELAY5 released: RF_IN connected straight to the antenna) until the
 * frequency is measured and the LPF selected. Switching LPF relays in bypass
 * is safe — they sit at the PA output, not in the bypass path.
 *
 * Transitions:
 *   RX         --request-->           MEASURE (automatic band)
 *   RX         --request, manual band--> TX (LPF preset while idle) or
 *                                     LPF_SETTLE (relay just switched)
 *   MEASURE    --no request-->        RX
 *   MEASURE    --3 windows in a row: same frequency (±1%), same band,
 *                 Vf ≥ RFS_MIN_VF_MV; LPF already set--> TX
 *   MEASURE    --same, other LPF-->   LPF_SETTLE (relay switched)
 *   MEASURE    --RFS_MEASURE_TIMEOUT_MS without a decision--> NO_BAND
 *   LPF_SETTLE --RFS_RELAY_SETTLE_MS, request present--> TX
 *   LPF_SETTLE --no request-->        RX
 *   TX         --no request-->        HANG (or straight to RX with hang = 0)
 *   HANG       --request-->           TX; over the first RFS_MEASURE_TIMEOUT_MS
 *                                     the band is re-checked (AUTO only):
 *                                     3 agreeing windows on another LPF -->
 *                                     LPF_SETTLE (D4 = 0, relay switched)
 *   HANG       --hang expired-->      RX
 *   NO_BAND    --no request-->        RX
 *   any        --inhibit-->           INHIBIT (D4 = 0 immediately)
 *   INHIBIT    --inhibit cleared and no request--> RX
 *   RX         --rf_switch_bias_mode(true)--> BIAS (LPF selected; D4 = 1
 *                                         after RFS_RELAY_SETTLE_MS)
 *   BIAS       --false / timeout / request / inhibit--> RX (D4 = 0)
 * D4 = 1 only in TX, HANG and BIAS.
 *
 * Reaction time (AUTO): 3 ms to the first window + 2 × 2 ms confirmation
 * ≈ 7 ms on the same band, + RFS_RELAY_SETTLE_MS when the band changes.
 *
 * Hardware limitation: RELAY5 and the PA bias are switched by the same D4
 * line, so the firmware cannot ensure "relay first, then bias".
 */
#include "rf_switch.h"
#include "adc.h"
#include "config.h"
#include "freq.h"
#include "pins.h"
#include "timebase.h"

#include <avr/interrupt.h>
#include <avr/io.h>
#include <util/atomic.h>

/** Counter window for the decision, ms: an 8 kHz step, ample for the bands. */
#define RFS_MEAS_WINDOW_MS       2u
/** The first decision comes after this many full ms since measuring began:
 *  the first ms may be partial (RF appeared mid-way), so it is skipped. */
#define RFS_MEAS_FIRST_TICKS     (1u + RFS_MEAS_WINDOW_MS)
/** How many windows in a row must agree in frequency (band_khz_agree) and
 *  band. On 10 m with weak drive the counter misses periods and gives random
 *  values (on the board: 3832, 5416, 1912 kHz instead of 28.35 MHz); with
 *  two windows comparing only the band, a random match selected the
 *  80/60/160 m filter at 28 MHz. Three windows with a 1% tolerance do not. */
#define RFS_MEAS_CONFIRM         3u
/** Minimum forward voltage for a decision, mV at pin A1.
 *  In bypass the bridge measures the transceiver's power. Measured on the
 *  board (10 m, meter mode, decreasing power): at Vf ≥ 99 mV (0.4 W) the
 *  counter is right in every window, at 84 mV (0.3 W) it already fails
 *  (24.24 MHz instead of 28.35), below ~70 mV it does not count at all. The
 *  95 mV threshold is just above the failure point. The minimum drive is set
 *  by the counter input sensitivity (D11/D12, U4); firmware cannot lower it. The main guard against bad counts is RFS_MEAS_CONFIRM agreeing
 *  windows; this threshold only rejects a signal that is far too weak.
 *  (RFS_MIN_VF_MV lives in rf_switch.h: the display uses it too.) */
/** No decision for longer than this — NO_BAND (frequency not in the table or
 *  the signal is too weak for the counter). */
#define RFS_MEASURE_TIMEOUT_MS   30u
/** LPF relay operate time including bounce, ms. The relay type is not
 *  given on the board; signal relays of this class operate in ≤ 5 ms with
 *  ≤ 5 ms bounce — 15 ms is taken with margin. To be checked with a datasheet/scope. */
#define RFS_RELAY_SETTLE_MS      15u
/** Bias adjust limit, ms (agreed: ≤ 60 s).
 *  With no input signal the stage dissipates only the quiescent current, but
 *  the adjustment should not be left on indefinitely. */
#define RFS_BIAS_MAX_MS          60000UL

static rfs_state_t s_state;          /* changed only in the main loop */
static uint8_t   s_inhibit;          /* RFS_INHIBIT_* mask */
static band_t    s_band;             /* band the LPF is set for */
static uint16_t  s_last_khz;
static uint32_t  s_t0_ms;            /* start of the current state */
static uint16_t  s_meas_tick0;       /* freq_tick() at the start of measuring */
static uint16_t  s_meas_next;        /* full ms to wait until the next window */
static band_t    s_candidate;        /* band of the previous window */
static uint16_t  s_cand_khz;         /* frequency of the previous window */
static uint8_t   s_agree;            /* how many windows in a row agreed */
static uint16_t  s_last_vf_mv;       /* Vf at the last decision (log) */
static bool      s_verify;           /* TX re-entered from HANG: band being re-checked */
static volatile uint8_t s_req_edge;  /* INT0: a falling edge since the last service() */

/* INT0 on the falling edge: a request may be shorter than a main loop pass. The
 * flag guarantees the state machine sees it; the transition itself is in service(). */
ISR(INT0_vect)
{
    s_req_edge = 1;
}

static void enter(rfs_state_t st)
{
    s_state = st;
    s_verify = false;
    s_t0_ms = timebase_ms();
}

static void txen(bool on)
{
    pins_txen_set(on);
}

static void select_band(band_t b)
{
    /* Invariant: the LPF changes only while D4 = 0. */
    if (pins_txen_get()) {
        return;
    }
    s_band = b;
    pins_lpf_select(band_lpf(b));
}

void rf_switch_init(band_t start_band)
{
    txen(false);
    select_band(start_band);
    s_state   = RFS_RX;
    s_inhibit = 0;

    EICRA = (uint8_t)((EICRA & (uint8_t)~(_BV(ISC01) | _BV(ISC00))) | _BV(ISC01));
    EIFR  = _BV(INTF0);
    EIMSK |= _BV(INT0);
}

static bool request_active(void)
{
    uint8_t edge;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        edge = s_req_edge;
        s_req_edge = 0;
    }
    return pins_txreq_active() || edge;
}

/** Restart the window sequence of the measurement. */
static void meas_reset(void)
{
    s_meas_tick0 = freq_tick();
    s_meas_next  = RFS_MEAS_FIRST_TICKS;
    s_candidate  = BAND_NONE;
    s_cand_khz   = 0;
    s_agree      = 0;
}

static void start_measure(void)
{
    meas_reset();
    enter(RFS_MEASURE);
}

/** Take the next window if it is due. need_vf: require Vf ≥ RFS_MIN_VF_MV
 *  (in bypass; in TX the bridge is after the LPF and a wrong filter shows
 *  little Vf, so the check is off there).
 *  @return the band confirmed by RFS_MEAS_CONFIRM windows in a row with
 *          matching frequency and band, BAND_NONE otherwise. */
static band_t meas_window(bool need_vf)
{
    uint16_t elapsed_ticks = (uint16_t)(freq_tick() - s_meas_tick0);
    if (elapsed_ticks < s_meas_next) {
        return BAND_NONE;
    }
    s_meas_next = (uint16_t)(elapsed_ticks + RFS_MEAS_WINDOW_MS);

    uint32_t hz = freq_window_hz(RFS_MEAS_WINDOW_MS);
    uint16_t khz = (hz / 1000u > UINT16_MAX) ? UINT16_MAX : (uint16_t)(hz / 1000u);
    uint16_t vf = adc_pin_mv(PIN_ADC_VFWD_CH);
    /* Weak signal — do not trust the frequency (see RFS_MIN_VF_MV). */
    band_t b = (!need_vf || vf >= RFS_MIN_VF_MV) ? band_from_khz(khz, s_band) : BAND_NONE;

    if (b != BAND_NONE && b == s_candidate && band_khz_agree(khz, s_cand_khz)) {
        s_agree++;
    } else {
        s_agree = (b != BAND_NONE) ? 1u : 0u;
    }
    s_candidate = b;
    s_cand_khz  = khz;
    s_last_khz  = khz;
    s_last_vf_mv = vf;
    return (s_agree >= RFS_MEAS_CONFIRM) ? b : BAND_NONE;
}

/** Measuring in bypass, then keying TX on the confirmed band. */
static void service_measure(void)
{
    band_t b = meas_window(true);
    if (b != BAND_NONE) {
        if (b == s_band) {
            txen(true);
            enter(RFS_TX);
        } else {
            select_band(b);
            enter(RFS_LPF_SETTLE);
        }
        return;
    }
    if (timebase_elapsed(s_t0_ms, RFS_MEASURE_TIMEOUT_MS)) {
        /* For the log — what the counter measures now. */
        uint32_t hz_now = freq_window_hz(RFS_MEAS_WINDOW_MS);
        s_last_khz = (hz_now / 1000u > UINT16_MAX) ? UINT16_MAX : (uint16_t)(hz_now / 1000u);
        enter(RFS_NO_BAND);
    }
}

/** TX re-entered from HANG without measuring: the transceiver may have
 *  changed band during the hang time. A steady carrier on another LPF —
 *  PA off, relay switched, keyed again after it settles. */
static void service_verify(void)
{
    band_t b = meas_window(false);
    if (b != BAND_NONE) {
        s_verify = false;
        if (band_lpf(b) != band_lpf(s_band)) {
            txen(false);
            select_band(b);
            enter(RFS_LPF_SETTLE);
        } else {
            s_band = b;                /* same relay: name only */
        }
    } else if (timebase_elapsed(s_t0_ms, RFS_MEASURE_TIMEOUT_MS)) {
        s_verify = false;              /* no steady carrier — nothing to judge */
    }
}

void rf_switch_service(void)
{
    bool req = request_active();

    if (s_inhibit != 0u && s_state != RFS_INHIBIT) {
        txen(false);
        enter(RFS_INHIBIT);
    }

    band_t manual = (band_t)config_get()->manual_band;

    switch (s_state) {
    case RFS_RX:
        if (manual != BAND_NONE) {
            /* Manual band: no frequency measurement. The LPF is preset while
             * idle (D4 = 0), so a request keys TX at once. */
            if (req) {
                s_last_khz = 0;        /* not measured: don't log a stale value */
                s_last_vf_mv = 0;
            }
            if (s_band != manual) {
                select_band(manual);
                /* Restart the timer: the relay contacts need RFS_RELAY_SETTLE_MS. */
                enter(req ? RFS_LPF_SETTLE : RFS_RX);
            } else if (req && timebase_elapsed(s_t0_ms, RFS_RELAY_SETTLE_MS)) {
                txen(true);
                enter(RFS_TX);
            } else if (req) {
                enter(RFS_LPF_SETTLE);
            }
        } else if (req) {
            start_measure();
        }
        break;

    case RFS_MEASURE:
        if (!req) {
            enter(RFS_RX);
        } else {
            service_measure();
        }
        break;

    case RFS_LPF_SETTLE:
        if (!req) {
            enter(RFS_RX);
        } else if (timebase_elapsed(s_t0_ms, RFS_RELAY_SETTLE_MS)) {
            txen(true);
            enter(RFS_TX);
        }
        break;

    case RFS_TX:
        if (!req) {
            if (config_hang_ms() == 0u) {
                txen(false);
                enter(RFS_RX);
            } else {
                enter(RFS_HANG);
            }
        } else if (s_verify) {
            service_verify();
        }
        break;

    case RFS_HANG:
        if (req) {
            enter(RFS_TX);
            if (manual == BAND_NONE) {
                meas_reset();
                s_verify = true;
            }
        } else if (timebase_elapsed(s_t0_ms, config_hang_ms())) {
            txen(false);
            enter(RFS_RX);
        }
        break;

    case RFS_NO_BAND:
        if (!req) {
            enter(RFS_RX);
        }
        break;

    case RFS_INHIBIT:
        if (s_inhibit == 0u && !req) {
            enter(RFS_RX);
        }
        break;

    case RFS_BIAS:
        if (req || timebase_elapsed(s_t0_ms, RFS_BIAS_MAX_MS)) {
            txen(false);
            enter(RFS_RX);
        } else if (!pins_txen_get() && timebase_elapsed(s_t0_ms, RFS_RELAY_SETTLE_MS)) {
            txen(true);
        }
        break;

    case RFS_STATE_COUNT:
    default:
        /* Unknown state (RAM corruption): safe in RX. */
        txen(false);
        enter(RFS_RX);
        break;
    }
}

bool rf_switch_bias_mode(bool on)
{
    if (!on) {
        if (s_state == RFS_BIAS) {
            txen(false);
            enter(RFS_RX);
        }
        return false;
    }
    if (s_state != RFS_RX || s_inhibit != 0u || pins_txreq_active()) {
        return false;
    }
    if (s_band == BAND_NONE) {
        select_band(BAND_40M);
    }
    /* service() turns D4 on after RFS_RELAY_SETTLE_MS: the LPF relays may
     * have just switched. */
    enter(RFS_BIAS);
    return true;
}

uint32_t rf_switch_bias_left_ms(void)
{
    if (s_state != RFS_BIAS) {
        return 0;
    }
    uint32_t el = timebase_ms() - s_t0_ms;
    return (el >= RFS_BIAS_MAX_MS) ? 0u : RFS_BIAS_MAX_MS - el;
}

void rf_switch_inhibit_set(uint8_t mask)
{
    s_inhibit |= mask;
    txen(false);
    if (s_state != RFS_INHIBIT) {
        enter(RFS_INHIBIT);
    }
}

void rf_switch_inhibit_clear(uint8_t mask)
{
    s_inhibit &= (uint8_t)~mask;
}

rfs_state_t rf_switch_state(void)
{
    return s_state;
}

band_t rf_switch_band(void)
{
    return s_band;
}

uint16_t rf_switch_last_khz(void)
{
    return s_last_khz;
}

uint16_t rf_switch_last_vf_mv(void)
{
    return s_last_vf_mv;
}

bool rf_switch_can_block(void)
{
    return s_state != RFS_MEASURE && s_state != RFS_LPF_SETTLE && !s_verify;
}

bool rf_switch_idle(void)
{
    return (s_state == RFS_RX || s_state == RFS_INHIBIT) && !pins_txreq_active();
}

const char *rf_switch_state_name(rfs_state_t st)
{
    static const char *const NAMES[RFS_STATE_COUNT] = {
        "RX", "MEASURE", "LPF_SETTLE", "TX", "HANG", "NO_BAND", "INHIBIT", "BIAS"
    };
    return (st < RFS_STATE_COUNT) ? NAMES[st] : "?";
}
