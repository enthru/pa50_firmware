/*
 * band.c — band table (kHz) and mapping to the LPF relays.
 *
 * Edges are the IARU Region 1 amateur bands, 60 m per WRC-15
 * (5351.5–5366.5) widened for national allocations 5250–5450.
 * 160 m goes TEMPORARILY through the 80 m filter (owner's decision, until it
 * has its own filter): that filter passes up to ~4.5 MHz, so the 2nd harmonic
 * of 160 m (3.6–4.0 MHz) is NOT suppressed. Fine into a dummy load; on an
 * antenna the harmonic is radiated.
 * Outside the table (below 160 m, between bands, above 29.7 MHz) — BAND_NONE:
 * there is no suitable filter or it would not suppress harmonics (e.g. at
 * 9 MHz the 30–17 m filter would pass 18 MHz), so TX is not enabled.
 */
#include "band.h"

#include <stddef.h>

typedef struct {
    uint16_t lo_khz;
    uint16_t hi_khz;
    lpf_t    lpf;
    char     name[4];
} band_info_t;

/* Index = band_t - 1. Ordered by ascending frequency. */
static const band_info_t BANDS[BAND_COUNT - 1] = {
    { 1810u,  2000u,  LPF_80M,    "160" },  /* TEMPORARY, harmonics not suppressed */
    { 3500u,  4000u,  LPF_80M,    "80m" },
    { 5250u,  5450u,  LPF_40M,    "60m" },  /* 60 m through the 40 m filter: agreed */
    { 7000u,  7300u,  LPF_40M,    "40m" },
    { 10100u, 10150u, LPF_30_17M, "30m" },
    { 14000u, 14350u, LPF_30_17M, "20m" },
    { 18068u, 18168u, LPF_30_17M, "17m" },
    { 21000u, 21450u, LPF_15_10M, "15m" },
    { 24890u, 24990u, LPF_15_10M, "12m" },
    { 28000u, 29700u, LPF_15_10M, "10m" },
};

_Static_assert(sizeof BANDS / sizeof BANDS[0] == BAND_COUNT - 1, "table and band_t out of sync");

static const band_info_t *info(band_t b)
{
    if (b <= BAND_NONE || b >= BAND_COUNT) {
        return NULL;
    }
    return &BANDS[b - 1];
}

/** khz within [lo - margin, hi + margin] without uint16_t overflow. */
static int in_range(uint16_t khz, const band_info_t *bi, uint16_t margin)
{
    uint16_t lo = (bi->lo_khz > margin) ? (uint16_t)(bi->lo_khz - margin) : 0u;
    uint32_t hi = (uint32_t)bi->hi_khz + margin;
    return khz >= lo && (uint32_t)khz <= hi;
}

band_t band_from_khz(uint16_t khz, band_t current)
{
    const band_info_t *cur = info(current);
    if (cur != NULL && in_range(khz, cur, BAND_HYSTERESIS_KHZ)) {
        return current;
    }
    for (uint8_t i = 0; i < BAND_COUNT - 1; i++) {
        if (in_range(khz, &BANDS[i], BAND_EDGE_TOL_KHZ)) {
            return (band_t)(i + 1);
        }
    }
    return BAND_NONE;
}

bool band_khz_agree(uint16_t a_khz, uint16_t b_khz)
{
    uint16_t hi = (a_khz > b_khz) ? a_khz : b_khz;
    uint16_t diff = (a_khz > b_khz) ? (uint16_t)(a_khz - b_khz) : (uint16_t)(b_khz - a_khz);
    uint32_t tol = (uint32_t)hi * BAND_AGREE_PERMILLE / 1000u;
    if (tol < BAND_EDGE_TOL_KHZ) {
        tol = BAND_EDGE_TOL_KHZ;
    }
    return hi != 0u && diff <= tol;
}

lpf_t band_lpf(band_t band)
{
    const band_info_t *bi = info(band);
    return bi ? bi->lpf : LPF_NONE;
}

const char *band_name(band_t band)
{
    const band_info_t *bi = info(band);
    return bi ? bi->name : "--";
}
