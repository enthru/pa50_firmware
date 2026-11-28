/*
 * timebase.h — system time in milliseconds (Timer0).
 *
 * Circuit: only Y1 16 MHz (clock). Uses no pins.
 * Timer0 belongs to this module entirely; Timer1/Timer2 to the frequency counter (freq.c).
 */
#ifndef TIMEBASE_H
#define TIMEBASE_H

#include <stdbool.h>
#include <stdint.h>

/** Start Timer0 in CTC mode with a 1 kHz interrupt. Does not enable
 *  interrupts globally — main does that after all modules are initialised. */
void timebase_init(void);

/** Milliseconds since timebase_init(). Wraps after ~49.7 days;
 *  compare only by difference: (uint32_t)(now - t0) >= interval. */
uint32_t timebase_ms(void);

/** true if at least interval_ms has passed since t0_ms (correct across
 *  counter wrap-around). */
bool timebase_elapsed(uint32_t t0_ms, uint32_t interval_ms);

#endif
