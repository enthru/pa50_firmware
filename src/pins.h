/*
 * pins.h — the complete Micro PA50 rev 2.7.5 pin map in one place.
 *
 * This is the ONLY file that touches PORTx/DDRx/PINx of the general-purpose
 * lines directly. Other modules use the inline functions below.
 * Peripheral modules with fixed pins (TWI, UART, ADC, T1) configure only
 * their own peripheral registers; which pin belongs to them is listed here.
 *
 * Schematic: Schematic_MicroPA50_V2.7.5 (EasyEDA, csqwdy, 2023-09-28),
 * U5 = ATmega328P, Y1 = 16 MHz.
 *
 * Signal             Pin    Arduino  Circuit node
 * -----------------  -----  -------  -------------------------------------------
 * Vrev               PC0    A0       TR1 -> D17 -> R37/R36 (reflected wave)
 * Vfwd               PC1    A1       TR1 -> D16 -> R33/R32 (forward wave)
 * Band voltage       PC2    A2       J5.2 Band_ICOM-817 -> divider R40/R41 10k/10k
 * Supply voltage     PC3    A3       +13.8V -> divider R56 39k / R57 10k
 * SDA / SCL          PC4/5  A4/A5    display board connector U10 (TWI)
 * RXD / TXD          PD0/1  D0/D1    connector J1
 * TX request         PD2    D2       INT0; pull-up R39 10k, PTT_IN via R50 1k,
 *                                    collector of Q11 (RF detector). Active LOW.
 * KEY                PD3    D3       U10.1, FN button on the display board
 * TX enable          PD4    D4       Q14 -> RELAY5 (bypass/amplifier),
 *                                    Q10 -> PTT -> Q12 -> U1 (+8V bias), TX LED.
 *                                    Active HIGH.
 * Counter input      PD5    D5       T1; output Q4 (pin 7) of U6 74HC4060, divide by 16
 * LPF 15–10 m        PD6    D6       Q4 -> RELAY1
 * LPF 30–17 m        PD7    D7       Q5 -> RELAY2
 * LPF 40 m           PB0    D8       Q6 -> RELAY3
 * LPF 80 m           PB1    D9       Q7 -> RELAY4
 * Buzzer             PB2    D10      Q13 -> BUZZER
 * 1-Wire DS18B20     PB3    D11      U7 DQ, pull-up R31 4.7k (shared with MOSI)
 * Fan                PB4    D12      Q8 AO3400 (shared with MISO), no hardware PWM
 * Spare (was K1)     PB5    D13      Q3 -> K1, relay removed (shared with SCK)
 *
 * Why pins_init_safe() is called from .init3 rather than main():
 *  - after any reset all pins are inputs (Hi-Z). The gates of switches
 *    Q3..Q7, Q13, Q14 (2N7002) are driven through a series 10k and
 *    protected by a gate-source zener, but the schematic has NO pull-down
 *    on the gate — it floats until the firmware drives it.
 *    Q10 (bias) is pulled to ground by R47 10k and is safe by itself.
 *  - so the first thing done after reset is driving all outputs to 0.
 */
#ifndef PINS_H
#define PINS_H

#include "lpf.h"

#include <avr/io.h>
#include <stdbool.h>
#include <stdint.h>
#include <util/atomic.h>

/* ---- Bit numbers ------------------------------------------------------- */

/* Port D */
#define PIN_TXREQ_BIT    PD2   /* input, active low, INT0 */
#define PIN_KEY_BIT      PD3   /* input, FN button */
#define PIN_TXEN_BIT     PD4   /* output, 1 = transmit */
#define PIN_FREQ_BIT     PD5   /* input, T1 */
#define PIN_LPF1_BIT     PD6   /* output, RELAY1 15–10 m */
#define PIN_LPF2_BIT     PD7   /* output, RELAY2 30–17 m */

/* Port B */
#define PIN_LPF3_BIT     PB0   /* output, RELAY3 40 m */
#define PIN_LPF4_BIT     PB1   /* output, RELAY4 80 m */
#define PIN_BUZZ_BIT     PB2   /* output, buzzer */
#define PIN_OW_BIT       PB3   /* 1-Wire, open drain emulated via DDR */
#define PIN_FAN_BIT      PB4   /* output, fan */
#define PIN_SPARE_BIT    PB5   /* output, held at 0 (Q3 off) */

/* Port C (analogue and TWI): configured by adc.c / i2c.c; ADC channel numbers */
#define PIN_ADC_VREV_CH  0u
#define PIN_ADC_VFWD_CH  1u
#define PIN_ADC_BAND_CH  2u
#define PIN_ADC_VSUP_CH  3u

#define PORTD_LPF_MASK  (_BV(PIN_LPF1_BIT) | _BV(PIN_LPF2_BIT))
#define PORTB_LPF_MASK  (_BV(PIN_LPF3_BIT) | _BV(PIN_LPF4_BIT))
#define PORTD_OUT_MASK  (_BV(PIN_TXEN_BIT) | PORTD_LPF_MASK)
#define PORTB_OUT_MASK  (PORTB_LPF_MASK | _BV(PIN_BUZZ_BIT) | \
                         _BV(PIN_FAN_BIT) | _BV(PIN_SPARE_BIT))

/* ---- 1-Wire line (used only by ds18b20.c) --------------------------------
 * Open drain: the PORT bit is always 0; "release" = input (R31 pulls the line up),
 * "pull" = output driving 0. */
#define OW_DDR   DDRB
#define OW_PORT  PORTB
#define OW_PINR  PINB
#define OW_BIT   PIN_OW_BIT

/* ---- LPF selection ------------------------------------------------------ */

/* lpf_t is in lpf.h */

/**
 * Put all outputs into the safe (de-energised) state and set the
 * directions. Safe: TX off, all relays off, buzzer and fan off,
 * PB5 = 0. Called from .init3 (before .data/.bss initialisation and main);
 * calling it again at any time is fine.
 * Side effects: rewrites its own bits of DDRB/DDRD/PORTB/PORTD; does not
 * enable the internal pull-up on PD2 (there is an external R39), enables it on
 * PD3 (KEY) — the main board has no pull-up on that line.
 */
static inline void pins_init_safe(void)
{
    PORTD &= (uint8_t)~PORTD_OUT_MASK;
    PORTB &= (uint8_t)~PORTB_OUT_MASK;
    DDRD  |= PORTD_OUT_MASK;
    DDRB  |= PORTB_OUT_MASK;

    DDRD  &= (uint8_t)~(_BV(PIN_TXREQ_BIT) | _BV(PIN_KEY_BIT) | _BV(PIN_FREQ_BIT));
    PORTD &= (uint8_t)~(_BV(PIN_TXREQ_BIT) | _BV(PIN_FREQ_BIT));
    PORTD |= _BV(PIN_KEY_BIT);

    OW_DDR  &= (uint8_t)~_BV(OW_BIT);
    OW_PORT &= (uint8_t)~_BV(OW_BIT);
}

/** TX enable line (PD4). true = transmit (RELAY5 and bias on). */
static inline void pins_txen_set(bool on)
{
    if (on) PORTD |= _BV(PIN_TXEN_BIT);
    else    PORTD &= (uint8_t)~_BV(PIN_TXEN_BIT);
}

/** What is currently written to the PD4 latch (the command, not feedback). */
static inline bool pins_txen_get(void)
{
    return (PORTD & _BV(PIN_TXEN_BIT)) != 0;
}

/**
 * Energise exactly one LPF relay (or none). All are released first,
 * then the wanted one is energised — never more than one relay at a time.
 * The caller must not call this while transmitting.
 */
static inline void pins_lpf_select(lpf_t lpf)
{
    PORTD &= (uint8_t)~PORTD_LPF_MASK;
    /* Two bits at once compile to in/andi/out, not sbi/cbi. The Timer0 ISR
     * writes PB2 (buzzer): if it ended a beep between the read and the write,
     * the stale PB2 = 1 would be written back and the buzzer would stay on. */
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        PORTB &= (uint8_t)~PORTB_LPF_MASK;
    }
    switch (lpf) {
    case LPF_15_10M: PORTD |= _BV(PIN_LPF1_BIT); break;
    case LPF_30_17M: PORTD |= _BV(PIN_LPF2_BIT); break;
    case LPF_40M:    PORTB |= _BV(PIN_LPF3_BIT); break;
    case LPF_80M:    PORTB |= _BV(PIN_LPF4_BIT); break;
    case LPF_NONE:
    case LPF_COUNT:
    default:         break;
    }
}

static inline void pins_buzzer_set(bool on)
{
    if (on) PORTB |= _BV(PIN_BUZZ_BIT);
    else    PORTB &= (uint8_t)~_BV(PIN_BUZZ_BIT);
}

/** Toggle PB2. Writing 1 to PINx toggles the PORTx bit (atomically). */
static inline void pins_buzzer_toggle(void)
{
    PINB = _BV(PIN_BUZZ_BIT);
}

static inline void pins_fan_set(bool on)
{
    if (on) PORTB |= _BV(PIN_FAN_BIT);
    else    PORTB &= (uint8_t)~_BV(PIN_FAN_BIT);
}

static inline bool pins_fan_get(void)
{
    return (PORTB & _BV(PIN_FAN_BIT)) != 0;
}

/** Level of the TX request line (PD2): true = request present (low level). */
static inline bool pins_txreq_active(void)
{
    return (PIND & _BV(PIN_TXREQ_BIT)) == 0;
}

/** Raw KEY level (PD3), true = high. The button is active low (confirmed on
 *  the board); debouncing is in ui.c. */
static inline bool pins_key_level(void)
{
    return (PIND & _BV(PIN_KEY_BIT)) != 0;
}

#endif /* PINS_H */
