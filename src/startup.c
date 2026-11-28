/*
 * startup.c — code in section .init3: runs right after the stack is set up
 * (.init2), BEFORE .bss is cleared / .data copied and before main().
 *
 * Why so early:
 *  1. Safe pin state (pins_init_safe): PD4 = 0 (RX) and all relays off a
 *     few microseconds after reset, not after the C runtime has started.
 *     Requirement: "after any reset — guaranteed RX".
 *  2. Watchdog. After a WDT reset the WDRF bit in MCUSR keeps the WDT
 *     enabled with the minimum 16 ms timeout (datasheet, "Watchdog Timer"):
 *     unless WDRF is cleared and the WDT disabled, the MCU would reboot
 *     endlessly before reaching main. main enables the WDT again.
 */
#include "startup.h"
#include "pins.h"

#include <avr/io.h>
#include <avr/wdt.h>

/* .noinit — not cleared at start-up, so the value written in .init3 survives. */
static uint8_t s_reset_flags __attribute__((section(".noinit")));

void startup_init3(void) __attribute__((naked, used, section(".init3")));
void startup_init3(void)
{
    pins_init_safe();
    s_reset_flags = MCUSR;
    MCUSR = 0;
    wdt_disable();
}

uint8_t startup_reset_flags(void)
{
    return s_reset_flags;
}
