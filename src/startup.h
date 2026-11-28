/*
 * startup.h — the earliest action after reset, and the reset cause.
 */
#ifndef STARTUP_H
#define STARTUP_H

#include <stdint.h>

/** MCUSR contents at reset (PORF, EXTRF, BORF, WDRF bits).
 *  Captured in .init3 before the register is cleared. */
uint8_t startup_reset_flags(void);

#endif
