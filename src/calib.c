/*
 * calib.c — storing and applying calibration.
 *
 * EEPROM: block at CALIB_EE_ADDR (0x340) — after the config settings
 * (0x300..). Format: magic, version, calib_t, CRC-16 (as in config.c).
 * Factory EEPROM data lies below 0x284 and is not touched.
 */
#include "calib.h"
#include "adc.h"

#include <avr/eeprom.h>
#include <stddef.h>
#include <util/crc16.h>

#define CALIB_EE_ADDR     0x340u
#define CALIB_MAGIC       0x4341u   /* 'CA' */
#define CALIB_VERSION     2u   /* 2: one curve per LPF */

/** Nominal divider R56 39k / R57 10k: (39 + 10) / 10 = 4.900. */
#define CALIB_VSUP_DIV_NOM_X1000   4900u
/** Allowed calibration limits — protection against typos in a command. */
#define CALIB_VREF_MIN_MV          4500u
#define CALIB_VREF_MAX_MV          5500u
#define CALIB_VSUP_DIV_MIN_X1000   4000u
#define CALIB_VSUP_DIV_MAX_X1000   6000u
/** Points below this detector voltage are rejected: this is the diode
 *  threshold region, where voltage barely depends on power. */
#define CALIB_MIN_POINT_MV         30u
/** Points closer than 2% in voltage are the same point (replace, not add). */
#define CALIB_SAME_POINT_PCT       2u

typedef struct {
    uint16_t magic;
    uint8_t  version;
    calib_t  data;
    uint16_t crc;
} calib_image_t;

static calib_t s_cal;

static uint16_t image_crc(const calib_image_t *img)
{
    const uint8_t *p = (const uint8_t *)img;
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < offsetof(calib_image_t, crc); i++) {
        crc = _crc16_update(crc, p[i]);
    }
    return crc;
}

void calib_defaults(void)
{
    s_cal.vref_mv = ADC_VREF_MV;
    s_cal.vsup_div_x1000 = CALIB_VSUP_DIV_NOM_X1000;
    calib_clear_points(LPF_NONE);
}

/** Curve of a filter, or NULL for LPF_NONE / an invalid value. */
static calib_curve_t *curve(lpf_t lpf)
{
    if (lpf == LPF_NONE || lpf >= LPF_COUNT) {
        return NULL;
    }
    return &s_cal.curve[lpf - 1u];
}

/** Validate data from EEPROM: limits and point ordering. */
static bool sane(const calib_t *c)
{
    if (c->vref_mv < CALIB_VREF_MIN_MV || c->vref_mv > CALIB_VREF_MAX_MV) return false;
    if (c->vsup_div_x1000 < CALIB_VSUP_DIV_MIN_X1000 ||
        c->vsup_div_x1000 > CALIB_VSUP_DIV_MAX_X1000) return false;
    for (uint8_t k = 0; k < CALIB_CURVES; k++) {
        const calib_curve_t *cv = &c->curve[k];
        if (cv->n_points > CALIB_MAX_POINTS) return false;
        for (uint8_t i = 1; i < cv->n_points; i++) {
            if (cv->points[i].mv <= cv->points[i - 1].mv) return false;
        }
    }
    return true;
}

void calib_init(void)
{
    calib_image_t img;
    eeprom_read_block(&img, (const void *)CALIB_EE_ADDR, sizeof img);
    if (img.magic == CALIB_MAGIC && img.version == CALIB_VERSION &&
        img.crc == image_crc(&img) && sane(&img.data)) {
        s_cal = img.data;
    } else {
        calib_defaults();
    }
}

const calib_t *calib_get(void)
{
    return &s_cal;
}

bool calib_power_valid(lpf_t lpf)
{
    const calib_curve_t *cv = curve(lpf);
    return cv != NULL && cv->n_points > 0u;
}

bool calib_add_point(lpf_t lpf, uint16_t mv, uint16_t dw)
{
    calib_curve_t *cv = curve(lpf);
    if (cv == NULL || mv < CALIB_MIN_POINT_MV || dw == 0u) {
        return false;
    }
    /* Replace a point with a close voltage. */
    for (uint8_t i = 0; i < cv->n_points; i++) {
        uint16_t m = cv->points[i].mv;
        uint16_t diff = (m > mv) ? (uint16_t)(m - mv) : (uint16_t)(mv - m);
        if ((uint32_t)diff * 100u <= (uint32_t)m * CALIB_SAME_POINT_PCT) {
            /* Remove it and insert the new one below: replacing in place
             * could move it past a neighbour, and a curve out of order is
             * rejected as a whole on the next start-up (sane()). */
            cv->n_points--;
            for (uint8_t j = i; j < cv->n_points; j++) {
                cv->points[j] = cv->points[j + 1u];
            }
            break;
        }
    }
    if (cv->n_points >= CALIB_MAX_POINTS) {
        return false;
    }
    /* Insert keeping the mv order. */
    uint8_t i = cv->n_points;
    while (i > 0u && cv->points[i - 1u].mv > mv) {
        cv->points[i] = cv->points[i - 1u];
        i--;
    }
    cv->points[i].mv = mv;
    cv->points[i].dw = dw;
    cv->n_points++;
    return true;
}

void calib_clear_points(lpf_t lpf)
{
    calib_curve_t *cv = curve(lpf);
    if (cv != NULL) {
        cv->n_points = 0;
        return;
    }
    for (uint8_t k = 0; k < CALIB_CURVES; k++) {
        s_cal.curve[k].n_points = 0;
    }
}

bool calib_set_vref(uint16_t avcc_mv)
{
    if (avcc_mv < CALIB_VREF_MIN_MV || avcc_mv > CALIB_VREF_MAX_MV) {
        return false;
    }
    s_cal.vref_mv = avcc_mv;
    return true;
}

bool calib_set_supply(uint16_t actual_mv, uint16_t pin_mv)
{
    if (pin_mv == 0u) {
        return false;
    }
    uint32_t k = ((uint32_t)actual_mv * 1000u + pin_mv / 2u) / pin_mv;
    if (k < CALIB_VSUP_DIV_MIN_X1000 || k > CALIB_VSUP_DIV_MAX_X1000) {
        return false;
    }
    s_cal.vsup_div_x1000 = (uint16_t)k;
    return true;
}

void calib_save(void)
{
    calib_image_t img;
    img.magic   = CALIB_MAGIC;
    img.version = CALIB_VERSION;
    img.data    = s_cal;
    img.crc     = image_crc(&img);
    eeprom_update_block(&img, (void *)CALIB_EE_ADDR, sizeof img);
}

/** Integer square root (rounded down). */
static uint16_t isqrt32(uint32_t x)
{
    uint32_t r = 0;
    uint32_t bit = 1UL << 30;
    while (bit > x) {
        bit >>= 2;
    }
    while (bit != 0u) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint16_t)r;
}

/** Amplitude is stored in units of 1/CALIB_AMP_SCALE √mW: in whole √mW at 2 W
 *  rounding gives ~3% error, ×16 gives under 0.2%. Limit: 0.1 W × 65535 =
 *  6553 W -> 16·√(6.55e6) = 40 960 — fits in uint16_t, and the square of the
 *  amplitude (≤ 65535²) fits in uint32_t. */
#define CALIB_AMP_SCALE      16u
#define CALIB_AMP_SCALE_SQ   (CALIB_AMP_SCALE * CALIB_AMP_SCALE)

/** Amplitude of a point: 0.1 W = 100 mW. */
static int32_t point_sqrt(const calib_point_t *p)
{
    return isqrt32((uint32_t)p->dw * 100u * CALIB_AMP_SCALE_SQ);
}

uint16_t calib_amplitude(lpf_t lpf, uint16_t mv)
{
    const calib_curve_t *cv = curve(lpf);
    if (cv == NULL || cv->n_points == 0u || mv == 0u) {
        return 0;
    }
    uint8_t n = cv->n_points;
    const calib_point_t *a;
    const calib_point_t *b;
    calib_point_t origin = { 0u, 0u };
    if (n == 1u) {
        a = &origin;                     /* single point: √P proportional to mv */
        b = &cv->points[0];
    } else if (mv <= cv->points[0].mv) {
        a = &cv->points[0];            /* below the first — along the first segment */
        b = &cv->points[1];
    } else {
        uint8_t i = 1;
        while (i < n - 1u && mv > cv->points[i].mv) {
            i++;
        }
        a = &cv->points[i - 1u];
        b = &cv->points[i];
    }
    int32_t sa = point_sqrt(a);
    int32_t sb = point_sqrt(b);
    int32_t dm = (int32_t)b->mv - (int32_t)a->mv;
    if (dm <= 0) {
        return 0;
    }
    int32_t s = sa + (sb - sa) * ((int32_t)mv - (int32_t)a->mv) / dm;
    if (s <= 0) {
        return 0;                        /* below the detector threshold */
    }
    return (s > (int32_t)UINT16_MAX) ? UINT16_MAX : (uint16_t)s;
}

uint32_t calib_power_mw(lpf_t lpf, uint16_t mv)
{
    uint32_t a = calib_amplitude(lpf, mv);
    return (a * a) / CALIB_AMP_SCALE_SQ;
}

uint16_t calib_adc_mv(uint16_t adc_sum)
{
    return (uint16_t)(((uint32_t)adc_sum * s_cal.vref_mv +
                       (ADC_OVERSAMPLE * ADC_FULL_SCALE) / 2u) /
                      (ADC_OVERSAMPLE * ADC_FULL_SCALE));
}

uint16_t calib_supply_mv(uint16_t pin_mv)
{
    return (uint16_t)(((uint32_t)pin_mv * s_cal.vsup_div_x1000 + 500u) / 1000u);
}
