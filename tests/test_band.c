/*
 * test_band.c — band table tests (band.c) on a PC: make test.
 * Checks edges, measurement tolerance, hysteresis and the LPF relay mapping —
 * an error here means transmitting through the wrong filter.
 */
#include "band.h"

#include <stdio.h>
#include <string.h>

static int s_fail;

#define CHECK(cond) do { if (!(cond)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); s_fail++; } } while (0)

static void test_inside_bands(void)
{
    CHECK(band_from_khz(1840, BAND_NONE) == BAND_160M);
    CHECK(band_from_khz(3650, BAND_NONE) == BAND_80M);
    CHECK(band_from_khz(5357, BAND_NONE) == BAND_60M);
    CHECK(band_from_khz(7113, BAND_NONE) == BAND_40M);   /* measured on the board */
    CHECK(band_from_khz(10120, BAND_NONE) == BAND_30M);
    CHECK(band_from_khz(14148, BAND_NONE) == BAND_20M);  /* measured on the board */
    CHECK(band_from_khz(18100, BAND_NONE) == BAND_17M);
    CHECK(band_from_khz(21200, BAND_NONE) == BAND_15M);
    CHECK(band_from_khz(24940, BAND_NONE) == BAND_12M);
    CHECK(band_from_khz(29600, BAND_NONE) == BAND_10M);
}

static void test_outside_bands(void)
{
    CHECK(band_from_khz(0, BAND_NONE) == BAND_NONE);
    CHECK(band_from_khz(1500, BAND_NONE) == BAND_NONE);   /* below 160 m */
    CHECK(band_from_khz(9000, BAND_NONE) == BAND_NONE);   /* between 40 and 30 m */
    CHECK(band_from_khz(16000, BAND_NONE) == BAND_NONE);
    CHECK(band_from_khz(27000, BAND_NONE) == BAND_NONE);  /* CB */
    CHECK(band_from_khz(50100, BAND_NONE) == BAND_NONE);  /* 6 m */
    CHECK(band_from_khz(65535, BAND_NONE) == BAND_NONE);
}

static void test_edge_tolerance(void)
{
    CHECK(band_from_khz(7000 - BAND_EDGE_TOL_KHZ, BAND_NONE) == BAND_40M);
    CHECK(band_from_khz(7000 - BAND_EDGE_TOL_KHZ - 1, BAND_NONE) == BAND_NONE);
    CHECK(band_from_khz(29700 + BAND_EDGE_TOL_KHZ, BAND_NONE) == BAND_10M);
    CHECK(band_from_khz(29700 + BAND_EDGE_TOL_KHZ + 1, BAND_NONE) == BAND_NONE);
}

static void test_hysteresis(void)
{
    /* The current band is left only outside ± hysteresis. */
    CHECK(band_from_khz(7300 + BAND_HYSTERESIS_KHZ, BAND_40M) == BAND_40M);
    CHECK(band_from_khz(7300 + BAND_HYSTERESIS_KHZ + 1, BAND_40M) == BAND_NONE);
    /* A new band is found from the table regardless of the current one. */
    CHECK(band_from_khz(14200, BAND_40M) == BAND_20M);
}

static void test_lpf_mapping(void)
{
    CHECK(band_lpf(BAND_NONE) == LPF_NONE);
    CHECK(band_lpf(BAND_160M) == LPF_80M);   /* temporary, see band.c */
    CHECK(band_lpf(BAND_80M) == LPF_80M);
    CHECK(band_lpf(BAND_60M) == LPF_40M);
    CHECK(band_lpf(BAND_40M) == LPF_40M);
    CHECK(band_lpf(BAND_30M) == LPF_30_17M);
    CHECK(band_lpf(BAND_20M) == LPF_30_17M);
    CHECK(band_lpf(BAND_17M) == LPF_30_17M);
    CHECK(band_lpf(BAND_15M) == LPF_15_10M);
    CHECK(band_lpf(BAND_12M) == LPF_15_10M);
    CHECK(band_lpf(BAND_10M) == LPF_15_10M);
    CHECK(band_lpf((band_t)BAND_COUNT) == LPF_NONE);
    /* Every band has a filter — every table frequency gives something other than LPF_NONE. */
    for (unsigned khz = 1; khz < 40000; khz++) {
        band_t b = band_from_khz((uint16_t)khz, BAND_NONE);
        if (b != BAND_NONE) CHECK(band_lpf(b) != LPF_NONE);
    }
    CHECK(strcmp(band_name(BAND_40M), "40m") == 0);
    CHECK(strcmp(band_name(BAND_NONE), "--") == 0);
}

static void test_agree(void)
{
    /* A steady carrier: agreement within one counter step. */
    CHECK(band_khz_agree(28352, 28344));
    CHECK(band_khz_agree(1816, 1824));
    CHECK(band_khz_agree(7112, 7112));
    /* Failing count on 10 m (readings from the board): no agreement. */
    CHECK(!band_khz_agree(3832, 5416));
    CHECK(!band_khz_agree(28352, 14176));     /* every second period missed */
    CHECK(!band_khz_agree(3832, 3600));
    CHECK(!band_khz_agree(0, 0));
}

int main(void)
{
    test_agree();
    test_inside_bands();
    test_outside_bands();
    test_edge_tolerance();
    test_hysteresis();
    test_lpf_mapping();
    if (s_fail == 0) {
        printf("test_band: OK\n");
    }
    return s_fail ? 1 : 0;
}
