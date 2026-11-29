/*
 * freq.h — frequency counter for the RF input signal.
 *
 * Path: RF_IN -> C57 -> R23/R24 -> C56 -> limiter D11/D12 (R21/R22)
 *        -> R20 -> U4 (two Schmitt-trigger buffers in series, 1Y->2A)
 *        -> U6 74HC4060 OSCIN, RESET grounded
 *        -> output Q4 (divide by 2^4 = 16) -> PD5 (T1).
 * The /16 divider is confirmed on the board: 7.113 and 14.148 MHz from a transceiver.
 *
 * Counting: Timer1 is clocked by T1 edges, Timer2 gives a 1 ms tick; every
 * millisecond the pulse count goes into a ring buffer. That gives two kinds
 * of measurement:
 *   - a short window (a few ms) — fast band detection when RF appears
 *     (the signal is present only while the transceiver transmits);
 *   - the long window FREQ_LONG_MS — an accurate value for display and UART.
 * Resources: Timer1 and Timer2 belong entirely to this module.
 */
#ifndef FREQ_H
#define FREQ_H

#include <stdbool.h>
#include <stdint.h>

/** Division ratio of U6 (output Q4). */
#define FREQ_PRESCALER_DIV   16u
/** Long window, ms: resolution 16 / 0.1 s = 160 Hz. */
#define FREQ_LONG_MS         100u
/** Depth of the per-millisecond count buffer; must be >= FREQ_LONG_MS. */
#define FREQ_RING_MS         128u

void freq_init(void);

/** Number of the last completed millisecond window (grows by 1 every ms,
 *  wraps around). Used to count how many full windows have passed. */
uint16_t freq_tick(void);

/**
 * Frequency over the last window_ms completed milliseconds.
 * @param window_ms 1..FREQ_RING_MS. Resolution = 16 kHz / window_ms.
 * @return frequency at RF_IN, Hz (0 if there is no signal).
 */
uint32_t freq_window_hz(uint8_t window_ms);

/**
 * Frequency over the long window (FREQ_LONG_MS), updated every FREQ_LONG_MS.
 * @param hz [out] frequency, Hz.
 * @return true if a new long window has completed since the previous call
 *         (the flag is shared by all callers — with several consumers use
 *         freq_long_seq()).
 */
bool freq_read(uint32_t *hz);

/** Number of the last completed long window (wraps around).
 *  Unlike the freq_read() flag it is not cleared by reading — each
 *  consumer tracks its own number, and they do not interfere. */
uint8_t freq_long_seq(void);

/** Raw counter counts (÷16 pulses) over the 1 ms ending at freq_tick() ==
 *  tick. Valid for the last FREQ_RING_MS ticks. */
uint16_t freq_count_ms(uint16_t tick);

#endif
