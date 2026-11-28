/*
 * test_calib.c — power curve tests (calib.c) on a PC: make test.
 * An interpolation error = wrong watts on screen and wrong protection thresholds.
 */
#include "calib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t g_stub_eeprom[1024];
static int s_fail;

#define CHECK(cond) do { if (!(cond)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); s_fail++; } } while (0)

/* |a - b| <= tol_pct% of b */
static int near(uint32_t a, uint32_t b, uint32_t tol_pct)
{
    uint32_t d = a > b ? a - b : b - a;
    return (uint64_t)d * 100u <= (uint64_t)b * tol_pct;
}

static void test_uncalibrated(void)
{
    calib_defaults();
    CHECK(!calib_power_valid(LPF_40M));
    CHECK(calib_power_mw(LPF_40M, 1000) == 0);
    CHECK(calib_power_mw(LPF_NONE, 1000) == 0);
}

static void test_single_point_is_proportional(void)
{
    calib_defaults();
    CHECK(calib_add_point(LPF_40M, 1000, 100));      /* 1000 mV = 10.0 W */
    CHECK(near(calib_power_mw(LPF_40M, 1000), 10000, 1));
    CHECK(near(calib_power_mw(LPF_40M, 2000), 40000, 1));   /* ×2 amplitude = ×4 power */
    CHECK(calib_power_mw(LPF_80M, 1000) == 0);       /* other curves untouched */
}

static void test_interpolation_and_order(void)
{
    calib_defaults();
    /* Added out of order — must get sorted. */
    CHECK(calib_add_point(LPF_15_10M, 2000, 500));   /* 50 W */
    CHECK(calib_add_point(LPF_15_10M, 400, 20));     /* 2 W */
    CHECK(calib_add_point(LPF_15_10M, 1000, 125));   /* 12.5 W */
    const calib_t *c = calib_get();
    CHECK(c->curve[LPF_15_10M - 1].n_points == 3);
    CHECK(c->curve[LPF_15_10M - 1].points[0].mv == 400);
    CHECK(c->curve[LPF_15_10M - 1].points[2].mv == 2000);
    /* Exact values at the points. */
    CHECK(near(calib_power_mw(LPF_15_10M, 400), 2000, 1));
    CHECK(near(calib_power_mw(LPF_15_10M, 1000), 12500, 1));
    CHECK(near(calib_power_mw(LPF_15_10M, 2000), 50000, 1));
    /* Monotonic over the whole range. */
    uint32_t prev = 0;
    for (uint16_t mv = 0; mv <= 3000; mv += 10) {
        uint32_t p = calib_power_mw(LPF_15_10M, mv);
        CHECK(p >= prev);
        prev = p;
    }
    /* Below the detector threshold — 0, no negative/overflowing values. */
    CHECK(calib_power_mw(LPF_15_10M, 1) < 2000);
}

static void test_replace_close_point(void)
{
    calib_defaults();
    CHECK(calib_add_point(LPF_80M, 1000, 100));
    CHECK(calib_add_point(LPF_80M, 1010, 110));      /* within 2% — replaced */
    CHECK(calib_get()->curve[LPF_80M - 1].n_points == 1);
    CHECK(calib_get()->curve[LPF_80M - 1].points[0].dw == 110);
}

static void test_replace_keeps_order(void)
{
    calib_defaults();
    CHECK(calib_add_point(LPF_80M, 100, 50));
    CHECK(calib_add_point(LPF_80M, 103, 60));
    CHECK(calib_add_point(LPF_80M, 102, 55));        /* replaces 100 */
    CHECK(calib_add_point(LPF_80M, 104, 65));        /* close to 102 and 103 */
    const calib_curve_t *cv = &calib_get()->curve[LPF_80M - 1];
    for (uint8_t i = 1; i < cv->n_points; i++) {
        CHECK(cv->points[i].mv > cv->points[i - 1].mv);
    }
}

static void test_rejects(void)
{
    calib_defaults();
    CHECK(!calib_add_point(LPF_40M, 5, 100));        /* below the detector threshold */
    CHECK(!calib_add_point(LPF_40M, 1000, 0));
    CHECK(!calib_add_point(LPF_NONE, 1000, 100));
    for (uint16_t i = 0; i < CALIB_MAX_POINTS; i++) {
        CHECK(calib_add_point(LPF_40M, (uint16_t)(100 + i * 200), (uint16_t)(10 + i * 50)));
    }
    CHECK(!calib_add_point(LPF_40M, 3000, 900));     /* curve full */
    CHECK(!calib_set_vref(4000));
    CHECK(calib_set_vref(4980));
    CHECK(calib_set_supply(13800, 2816));            /* 13.8 V / 2.816 V = 4.900 */
    CHECK(calib_get()->vsup_div_x1000 == 4901 || calib_get()->vsup_div_x1000 == 4900);
    CHECK(!calib_set_supply(13800, 1000));           /* 13.8 — out of range */
}

static void test_eeprom_roundtrip(void)
{
    memset(g_stub_eeprom, 0xFF, sizeof g_stub_eeprom);
    calib_init();                                    /* blank EEPROM -> nominal values */
    CHECK(!calib_power_valid(LPF_40M));
    CHECK(calib_add_point(LPF_40M, 800, 150));
    CHECK(calib_set_vref(4950));
    calib_save();
    calib_defaults();
    calib_init();
    CHECK(calib_power_valid(LPF_40M));
    CHECK(calib_get()->vref_mv == 4950);
    /* One corrupted byte — CRC mismatch, nominal values. */
    g_stub_eeprom[0x345] ^= 0x01;
    calib_init();
    CHECK(!calib_power_valid(LPF_40M));
    CHECK(calib_get()->vref_mv == 5000);
}

int main(void)
{
    test_uncalibrated();
    test_single_point_is_proportional();
    test_interpolation_and_order();
    test_replace_close_point();
    test_replace_keeps_order();
    test_rejects();
    test_eeprom_roundtrip();
    if (s_fail == 0) printf("test_calib: OK\n");
    return s_fail ? 1 : 0;
}
