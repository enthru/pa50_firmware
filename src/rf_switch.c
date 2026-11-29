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
 *   MEASURE    --no request for RFS_MEAS_HOLD_MS--> RX
 *   MEASURE    --3 agreeing 1 ms pairs: same frequency (±1%), same band
 *                 (RFS_MEAS_CONFIRM); LPF already set and settled--> TX
 *   MEASURE    --same, other LPF, or the relay selected less than
 *                 RFS_RELAY_SETTLE_MS ago (start-up / reset with RF
 *                 present)-->        LPF_SETTLE (relay switched)
 *   MEASURE    --RFS_MEASURE_TIMEOUT_MS without a decision--> NO_BAND
 *   NO_BAND    --measuring goes on; decision as in MEASURE--> TX / LPF_SETTLE
 *   LPF_SETTLE --RFS_RELAY_SETTLE_MS, request present--> TX
 *   LPF_SETTLE --no request for RFS_MEAS_HOLD_MS--> RX (a short gap must not
 *                                     lead back to MEASURE: a fresh decision on
 *                                     the band just selected would key TX at
 *                                     once, before the relay has settled)
 *   TX         --no request-->        HANG (or straight to RX with hang = 0)
 *   HANG       --request-->           TX; after a hang of RFS_MEAS_HOLD_MS or
 *                                     longer (the operator could have changed
 *                                     band) the band is re-checked over
 *                                     RFS_VERIFY_MS (AUTO only): 3 agreeing
 *                                     pairs on another LPF --> LPF_SETTLE
 *                                     (D4 = 0; the relay is switched only
 *                                     RFS_RELAY_SETTLE_MS later, once RELAY5
 *                                     has released). Shorter HANGs
 *                                     (request gaps of SSB/RF keying) neither
 *                                     start nor restart the re-check.
 *   HANG       --hang expired-->      RX
 *   NO_BAND    --no request for RFS_MEAS_HOLD_MS--> RX
 * Measuring never gives up while the request is held: with PTT pressed the
 * operator may start speaking (SSB) long after the key, and the first syllable
 * must still key the amplifier. Short request gaps do not restart it either:
 * the request also comes from the RF detector Q11, which drops between
 * syllables of SSB speech every few ms; the windows gathered so far are kept
 * (the amplifier stays in bypass meanwhile).
 *   any        --inhibit-->           INHIBIT (D4 = 0 immediately)
 *   INHIBIT    --inhibit cleared and no request--> RX; if the menu was the
 *                                     only reason, also with the request held
 *                                     (the menu closes on PTT: the transmission
 *                                     goes on through MEASURE, in bypass first)
 *   RX         --rf_switch_bias_mode(true)--> BIAS (LPF selected; D4 = 1
 *                                         after RFS_RELAY_SETTLE_MS)
 *   BIAS       --false / timeout / request / inhibit--> RX (D4 = 0)
 * D4 = 1 only in TX, HANG and BIAS.
 *
 * Reaction time (AUTO): ≥ 4 ms with a steady carrier on the same band
 * (+ RFS_RELAY_SETTLE_MS when the band changes); in SSB typically ~70 ms.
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

/** How many 1 ms readings must agree in frequency (band_khz_agree) and band
 *  for a decision; each reading must itself agree with the ms before it.
 *  Why so: in bypass the counter (÷16 → 1 ms counts) is exact only while the
 *  RF envelope stays above its input sensitivity. Recorded on the board in
 *  SSB (80 m, 3704 kHz = 231–232 counts): only ~15 % of the ms read right,
 *  the rest are lower and spread evenly from 0 to 220 (periods lost when the
 *  envelope dips); a higher count is rare (5 in 25 000, ≤ +7 %). Two adjacent
 *  ms agree almost only when both are right, so a pair is the unit of
 *  evidence; three pairs on the same frequency decide. In a replay of that
 *  recording (2 446 start points) no foreign band was chosen; the median
 *  time from a syllable to a decision dropped from ~340 to ~70 ms.
 *  The forward voltage is not checked any more: sampled once per 6.7 ms ADC
 *  cycle it rarely catches an SSB peak and only delayed the decision. A weak
 *  steady carrier that the counter cannot count (on 10 m below ~0.4 W, see
 *  RFS_MIN_VF_MV) gives random counts, which do not form agreeing pairs.
 *  The pair also covers the first, partial ms of a burst. */
#define RFS_MEAS_CONFIRM         3u
/** Readings older than this are not caught up after a long main loop pass. */
#define RFS_MEAS_MAX_LAG         32u
/** No decision for longer than this — NO_BAND is shown (frequency not in the
 *  table or no signal yet); measuring continues while the request is held. */
#define RFS_MEASURE_TIMEOUT_MS   30u
/** Measuring survives request gaps this long, ms (pauses between syllables). */
#define RFS_MEAS_HOLD_MS         250u
/** Band re-check after HANG -> TX, ms. In SSB a decision takes ~70 ms
 *  (median) and the request keeps dropping for a few ms (TX <-> HANG), so the
 *  window spans those gaps; with no steady carrier in it nothing is judged
 *  (PROT_BAND stays as the backstop). */
#define RFS_VERIFY_MS            500u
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
static uint8_t   s_inhibit_seen;     /* every reason since INHIBIT was entered */
static band_t    s_band;             /* band the LPF is set for */
static uint16_t  s_last_khz;
static uint32_t  s_t0_ms;            /* start of the current state */
static uint32_t  s_lpf_ms;           /* last LPF relay change */
static uint16_t  s_meas_tick;        /* last freq_tick() reading processed */
static uint16_t  s_prev_khz;         /* reading of the ms before (pair check) */
static band_t    s_candidate;        /* band being confirmed */
static uint16_t  s_cand_khz;         /* its frequency */
static uint8_t   s_agree;            /* how many pairs agreed with the candidate */
static uint16_t  s_last_vf_mv;       /* Vf at the last decision (log) */
static uint32_t  s_req_ms;           /* last time a request was seen */
static bool      s_verify;           /* TX re-entered from HANG: band being re-checked
                                        (kept across TX <-> HANG gaps) */
static uint32_t  s_verify_t0;        /* start of the re-check */
static band_t    s_pending;          /* LPF_SETTLE: band to switch to once RELAY5
                                        has released (BAND_NONE — none) */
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
    if (st != RFS_TX && st != RFS_HANG) {
        s_verify = false;
    }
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
    s_lpf_ms = timebase_ms();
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

/** Restart the measurement. */
static void meas_reset(void)
{
    s_meas_tick = freq_tick();
    s_prev_khz  = 0;
    s_agree     = 0;
}

static void start_measure(void)
{
    meas_reset();
    enter(RFS_MEASURE);
}

/** Process the 1 ms counter readings that arrived since the last call
 *  (see RFS_MEAS_CONFIRM).
 *  @return the confirmed band, BAND_NONE while undecided. */
static band_t meas_window(void)
{
    uint16_t now = freq_tick();
    if ((uint16_t)(now - s_meas_tick) > RFS_MEAS_MAX_LAG) {
        s_meas_tick = (uint16_t)(now - RFS_MEAS_MAX_LAG);
    }
    while (s_meas_tick != now) {
        s_meas_tick++;
        uint16_t khz = (uint16_t)(freq_count_ms(s_meas_tick) * (FREQ_PRESCALER_DIV));
        bool pair = band_khz_agree(khz, s_prev_khz);
        s_prev_khz = khz;
        band_t b = pair ? band_from_khz(khz, s_band) : BAND_NONE;
        if (b == BAND_NONE) {
            continue;                  /* no usable reading in this ms */
        }
        s_last_khz = khz;
        if (s_agree != 0u && b == s_candidate && band_khz_agree(khz, s_cand_khz)) {
            s_agree++;
        } else {
            s_candidate = b;
            s_cand_khz  = khz;
            s_agree     = 1;
        }
        if (s_agree >= RFS_MEAS_CONFIRM) {
            s_last_vf_mv = adc_pin_mv(PIN_ADC_VFWD_CH);
            return b;
        }
    }
    return BAND_NONE;
}

/** Measuring in bypass, then keying TX on the confirmed band. */
static void service_measure(void)
{
    band_t b = meas_window();
    if (b != BAND_NONE) {
        if (b != s_band) {
            select_band(b);
        }
        /* The relay may also have been energised just now by init: a reset
         * (DTR when the port opens, WDT) with the transceiver transmitting
         * decides within ~5 ms of start-up. */
        if (timebase_elapsed(s_lpf_ms, RFS_RELAY_SETTLE_MS)) {
            txen(true);
            enter(RFS_TX);
        } else {
            enter(RFS_LPF_SETTLE);
        }
        return;
    }
    if (s_state == RFS_MEASURE && timebase_elapsed(s_t0_ms, RFS_MEASURE_TIMEOUT_MS)) {
        /* For the log — what the counter measures now. */
        s_last_khz = (uint16_t)(freq_count_ms(freq_tick()) * (FREQ_PRESCALER_DIV));
        s_last_vf_mv = adc_pin_mv(PIN_ADC_VFWD_CH);
        enter(RFS_NO_BAND);
    }
}

/** TX re-entered from HANG without measuring: the transceiver may have
 *  changed band during the hang time. A steady carrier on another LPF —
 *  PA off, relay switched, keyed again after it settles. */
static void service_verify(void)
{
    band_t b = meas_window();
    if (b != BAND_NONE) {
        s_verify = false;
        if (band_lpf(b) != band_lpf(s_band)) {
            /* The carrier is on: an LPF relay switched right after D4 = 0
             * would open under power while RELAY5 is still releasing (and
             * leave the PA output unloaded). LPF_SETTLE switches it later. */
            txen(false);
            enter(RFS_LPF_SETTLE);
            s_pending = b;
        } else {
            s_band = b;                /* same relay: name only */
        }
    } else if (timebase_elapsed(s_verify_t0, RFS_VERIFY_MS)) {
        s_verify = false;              /* no steady carrier — nothing to judge */
    }
}

void rf_switch_service(void)
{
    bool req = request_active();
    if (req) {
        s_req_ms = timebase_ms();
    }
    /* Measuring: a gap shorter than RFS_MEAS_HOLD_MS keeps the measurement. */
    bool req_hold = req || !timebase_elapsed(s_req_ms, RFS_MEAS_HOLD_MS);

    if (s_inhibit != 0u && s_state != RFS_INHIBIT) {
        txen(false);
        s_inhibit_seen = s_inhibit;
        enter(RFS_INHIBIT);
    }

    band_t manual = (band_t)config_get()->manual_band;

    switch (s_state) {
    case RFS_RX:
        s_pending = BAND_NONE;         /* every way out of LPF_SETTLE leads here */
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
        if (!req_hold) {
            enter(RFS_RX);
        } else {
            service_measure();
        }
        break;

    case RFS_LPF_SETTLE:
        if (!req_hold) {
            enter(RFS_RX);
        } else if (timebase_elapsed(s_t0_ms, RFS_RELAY_SETTLE_MS)) {
            if (s_pending != BAND_NONE) {
                select_band(s_pending);  /* RELAY5 released: switch, then settle */
                s_pending = BAND_NONE;
                enter(RFS_LPF_SETTLE);
            } else if (req) {
                txen(true);
                enter(RFS_TX);
            }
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
            /* Only a pause long enough to turn the band knob starts a
             * re-check; a short gap continues the one in progress. */
            bool long_pause = timebase_elapsed(s_t0_ms, RFS_MEAS_HOLD_MS);
            enter(RFS_TX);
            if (manual == BAND_NONE && long_pause) {
                meas_reset();
                s_verify = true;
                s_verify_t0 = timebase_ms();
            }
        } else if (timebase_elapsed(s_t0_ms, config_hang_ms())) {
            txen(false);
            enter(RFS_RX);
        }
        break;

    case RFS_NO_BAND:
        if (!req_hold) {
            enter(RFS_RX);
        } else {
            service_measure();
        }
        break;

    case RFS_INHIBIT:
        /* After a protection (or meter mode) the request must go away first:
         * a stuck PTT does not key the amplifier again. */
        if (s_inhibit == 0u && (!req || s_inhibit_seen == RFS_INHIBIT_MENU)) {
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
    txen(false);
    if (s_state != RFS_INHIBIT) {
        s_inhibit_seen = 0;
        enter(RFS_INHIBIT);
    }
    s_inhibit |= mask;
    s_inhibit_seen |= mask;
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
    /* The re-check in TX does not block: the PA is already on, and the 1 ms
     * readings are caught up afterwards (RFS_MEAS_MAX_LAG covers a DS18B20
     * read or a display chunk), so it only costs a few ms of delay. */
    return s_state != RFS_MEASURE && s_state != RFS_LPF_SETTLE;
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
