/*
 * hwtest_main.c — hardware test firmware (stage 2).
 *
 * NOT the amplifier firmware: there is no RX/TX state machine, no protection
 * and no band selection. Its purpose is to check every part of the board separately.
 * Use it only with no RF on the input and no load on the output.
 *
 * What it does:
 *  - every HWT_REPORT_MS prints a line to UART (J1, 38400 8N1):
 *    ADC input voltages, DS18B20 temperature, frequency from T1,
 *    KEY and TX request (PD2) levels, INT0 falling edge count, output state;
 *  - on UART commands switches the LPF relays, fan, buzzer,
 *    scans the I2C bus (looking for the display controller's address);
 *  - D4 (RELAY5 + +8V bias) is switched on only after explicit confirmation,
 *    for HWT_TXEN_TEST_MS, and only with an LPF selected — the same rule as
 *    in the main firmware: never TX without a filter.
 *
 * Commands (single character, no Enter):
 *   h       help
 *   0       all LPF relays off
 *   1..4    energise one relay: 1 = RELAY1 15–10 m, 2 = RELAY2 30–17 m,
 *           3 = RELAY3 40 m, 4 = RELAY4 80 m
 *   c       cycle: RELAY1..RELAY4 for HWT_CYCLE_STEP_MS each, then all off
 *   t       request D4 = 1; then the word YES within HWT_CONFIRM_MS
 *           (a word, not a character: random garbage on RX must not key TX)
 *   f       fan on/off
 *   b       buzzer with a constant level (tests an active buzzer)
 *   p       buzzer with a 500 Hz square wave (tests a passive buzzer)
 *   s       I2C scan 0x08..0x77
 *   r       pause/resume telemetry
 */
#include "adc.h"
#include "buzzer.h"
#include "ds18b20.h"
#include "freq.h"
#include "i2c.h"
#include "pins.h"
#include "startup.h"
#include "timebase.h"
#include "uart.h"

#include <avr/interrupt.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <avr/wdt.h>
#include <stdbool.h>
#include <util/atomic.h>

/* ---- Test timing -------------------------------------------------------- */
#define HWT_REPORT_MS       500u    /* telemetry period; 2 lines/s are readable by eye */
#define HWT_CYCLE_STEP_MS   1000u   /* relays in the cycle: each one heard and seen */
#define HWT_CONFIRM_MS      5000u   /* window for typing the D4 confirmation */
#define HWT_TXEN_TEST_MS    2000u   /* D4 = 1 for no longer: enough to hear RELAY5
                                       and see the TX LED, without heating the stage */
#define HWT_BEEP_MS         200u

/* ---- Voltage dividers (nominal values from the schematic) -------------- */
#define HWT_BAND_DIV_TOP_OHM    10000u   /* R40 */
#define HWT_BAND_DIV_BOT_OHM    10000u   /* R41 */
#define HWT_VSUP_DIV_TOP_OHM    39000u   /* R56 */
#define HWT_VSUP_DIV_BOT_OHM    10000u   /* R57 */

/* ---- I2C addresses to scan (7 bit, excluding reserved ones) ------------ */
#define I2C_ADDR_FIRST  0x08u
#define I2C_ADDR_LAST   0x77u

/** Watchdog. The longest operation in the loop is reading the DS18B20
 *  (~6 ms) or an I2C probe with timeout (~1 ms per address, WDT reset on
 *  every address) — 500 ms gives an order of magnitude of margin. */
#define HWT_WDT_TIMEOUT     WDTO_500MS

/* INT0 falling edge counter — checks that the PD2 interrupt fires
 * from PTT_IN and from the RF detector Q11. */
static volatile uint16_t s_int0_edges;

typedef struct {
    lpf_t    lpf;              /* selected LPF relay */
    bool     cycling;          /* cycle c in progress */
    uint32_t cycle_t0_ms;
    bool     confirm_pending;  /* waiting for the word YES after t */
    uint8_t  confirm_pos;      /* how many letters of YES have been typed */
    uint32_t confirm_t0_ms;
    bool     txen_on;
    uint32_t txen_t0_ms;
    bool     report;           /* telemetry enabled */
    uint32_t report_t0_ms;
} hwt_state_t;

static hwt_state_t s_hwt;

ISR(INT0_vect)
{
    s_int0_edges++;
}

/** INT0 on the falling edge: the TX request is active low (R39 pulls up,
 *  PTT_IN or Q11 pull to ground). */
static void int0_init(void)
{
    EICRA = _BV(ISC01);          /* ISC01:ISC00 = 10 — falling edge */
    EIFR  = _BV(INTF0);
    EIMSK = _BV(INT0);
}

static uint32_t divider_scale_mv(uint16_t pin_mv, uint32_t top_ohm, uint32_t bot_ohm)
{
    return ((uint32_t)pin_mv * (top_ohm + bot_ohm) + bot_ohm / 2u) / bot_ohm;
}

static const char *lpf_name_P(lpf_t lpf)
{
    switch (lpf) {
    case LPF_15_10M: return PSTR("R1(15-10m)");
    case LPF_30_17M: return PSTR("R2(30-17m)");
    case LPF_40M:    return PSTR("R3(40m)");
    case LPF_80M:    return PSTR("R4(80m)");
    case LPF_NONE:
    case LPF_COUNT:
    default:         return PSTR("none");
    }
}

static void print_help(void)
{
    uart_puts_P(PSTR(
        "\r\nMicroPA50 HW test. No RF drive! Not a working amplifier firmware.\r\n"
        " h help | 0 LPF off | 1..4 LPF relay | c cycle relays\r\n"
        " t + YES  D4=1 for 2 s (needs LPF selected)\r\n"
        " f fan | b buzzer DC | p buzzer 500Hz | s I2C scan | r report on/off\r\n"));
}

static void print_reset_cause(uint8_t f)
{
    uart_puts_P(PSTR("reset:"));
    if (f & _BV(PORF))  uart_puts_P(PSTR(" power-on"));
    if (f & _BV(EXTRF)) uart_puts_P(PSTR(" external"));
    if (f & _BV(BORF))  uart_puts_P(PSTR(" brown-out"));
    if (f & _BV(WDRF))  uart_puts_P(PSTR(" WATCHDOG"));
    if ((f & (_BV(PORF) | _BV(EXTRF) | _BV(BORF) | _BV(WDRF))) == 0u) {
        uart_puts_P(PSTR(" none(jump to 0?)"));
    }
    uart_newline();
}

static void i2c_scan(void)
{
    uint8_t found = 0;
    uart_puts_P(PSTR("I2C scan:"));
    for (uint8_t a = I2C_ADDR_FIRST; a <= I2C_ADDR_LAST; a++) {
        wdt_reset();
        if (i2c_probe(a)) {
            uart_puts_P(PSTR(" 0x"));
            uart_put_hex8(a);
            found++;
        }
    }
    if (found == 0u) {
        uart_puts_P(PSTR(" nothing (pull-ups? connector?)"));
    }
    uart_newline();
}

/** Change the LPF relay. Refused while D4 is on: LPF relays are not
 *  switched under transmission. */
static void lpf_set(lpf_t lpf)
{
    if (s_hwt.txen_on) {
        uart_puts_P(PSTR("refused: D4 is on\r\n"));
        return;
    }
    s_hwt.lpf = lpf;
    pins_lpf_select(lpf);
    uart_puts_P(PSTR("LPF -> "));
    uart_puts_P(lpf_name_P(lpf));
    uart_newline();
}

static void txen_set(bool on)
{
    s_hwt.txen_on = on;
    pins_txen_set(on);
    if (on) {
        s_hwt.txen_t0_ms = timebase_ms();
    }
    uart_puts_P(on ? PSTR("D4 = 1 (RELAY5 + bias)\r\n") : PSTR("D4 = 0\r\n"));
}

static const char HWT_CONFIRM_WORD[] = "YES";
#define HWT_CONFIRM_LEN  (sizeof(HWT_CONFIRM_WORD) - 1u)

/** Waiting for confirmation: takes the letters of YES one at a time. Any other
 *  character cancels the request. @return true if the character was consumed. */
static bool handle_confirm(char c)
{
    if (!s_hwt.confirm_pending) {
        return false;
    }
    if (c != HWT_CONFIRM_WORD[s_hwt.confirm_pos]) {
        s_hwt.confirm_pending = false;
        uart_puts_P(PSTR("D4 request cancelled\r\n"));
        return false;            /* the character is handled as a normal command */
    }
    if (++s_hwt.confirm_pos == HWT_CONFIRM_LEN) {
        s_hwt.confirm_pending = false;
        s_hwt.cycling = false;
        txen_set(true);
    }
    return true;
}

static void handle_command(char c)
{
    if (handle_confirm(c)) {
        return;
    }

    switch (c) {
    case 'h': print_help(); break;
    case '0': s_hwt.cycling = false; lpf_set(LPF_NONE); break;
    case '1': s_hwt.cycling = false; lpf_set(LPF_15_10M); break;
    case '2': s_hwt.cycling = false; lpf_set(LPF_30_17M); break;
    case '3': s_hwt.cycling = false; lpf_set(LPF_40M); break;
    case '4': s_hwt.cycling = false; lpf_set(LPF_80M); break;
    case 'c':
        if (s_hwt.txen_on) {
            uart_puts_P(PSTR("refused: D4 is on\r\n"));
            break;
        }
        s_hwt.cycling = true;
        s_hwt.cycle_t0_ms = timebase_ms();
        lpf_set(LPF_15_10M);
        break;
    case 't':
        if (s_hwt.lpf == LPF_NONE) {
            uart_puts_P(PSTR("refused: select LPF (1..4) first\r\n"));
            break;
        }
        s_hwt.confirm_pending = true;
        s_hwt.confirm_pos = 0;
        s_hwt.confirm_t0_ms = timebase_ms();
        uart_puts_P(PSTR("D4=1 for 2 s. No RF input, dummy load on output. Type YES\r\n"));
        break;
    case 'f':
        pins_fan_set(!pins_fan_get());
        uart_puts_P(pins_fan_get() ? PSTR("fan on\r\n") : PSTR("fan off\r\n"));
        break;
    case 'b': buzzer_beep(HWT_BEEP_MS, BUZZER_DRIVE_DC);   break;
    case 'p': buzzer_beep(HWT_BEEP_MS, BUZZER_DRIVE_TONE); break;
    case 's': i2c_scan(); break;
    case 'r': s_hwt.report = !s_hwt.report; break;
    default:  break;
    }
}

/** Test timers: relay cycle steps, confirmation window, D4 switch-off. */
static void service_timers(void)
{
    if (s_hwt.txen_on && timebase_elapsed(s_hwt.txen_t0_ms, HWT_TXEN_TEST_MS)) {
        txen_set(false);
    }
    if (s_hwt.confirm_pending && timebase_elapsed(s_hwt.confirm_t0_ms, HWT_CONFIRM_MS)) {
        s_hwt.confirm_pending = false;
        uart_puts_P(PSTR("D4 request timed out\r\n"));
    }
    if (s_hwt.cycling && timebase_elapsed(s_hwt.cycle_t0_ms, HWT_CYCLE_STEP_MS)) {
        s_hwt.cycle_t0_ms = timebase_ms();
        lpf_t next = (lpf_t)(s_hwt.lpf + 1);
        if (next >= LPF_COUNT) {
            s_hwt.cycling = false;
            next = LPF_NONE;
        }
        lpf_set(next);
    }
}

static void print_report(void)
{
    uint16_t vrev = adc_pin_mv(PIN_ADC_VREV_CH);
    uint16_t vfwd = adc_pin_mv(PIN_ADC_VFWD_CH);
    uint16_t band = adc_pin_mv(PIN_ADC_BAND_CH);
    uint16_t vsup = adc_pin_mv(PIN_ADC_VSUP_CH);
    uint32_t hz;
    (void)freq_read(&hz);
    int16_t t_x10;
    ds18b20_status_t ts = ds18b20_get(&t_x10);
    uint16_t edges;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        edges = s_int0_edges;
    }

    uart_puts_P(PSTR("Vrev="));  uart_put_u32(vrev);
    uart_puts_P(PSTR(" Vfwd=")); uart_put_u32(vfwd);
    uart_puts_P(PSTR(" Band=")); uart_put_u32(band);
    uart_puts_P(PSTR("(in "));
    uart_put_u32(divider_scale_mv(band, HWT_BAND_DIV_TOP_OHM, HWT_BAND_DIV_BOT_OHM));
    uart_puts_P(PSTR(") Vsup=")); uart_put_u32(vsup);
    uart_puts_P(PSTR("(in "));
    uart_put_u32(divider_scale_mv(vsup, HWT_VSUP_DIV_TOP_OHM, HWT_VSUP_DIV_BOT_OHM));
    uart_puts_P(PSTR(")mV T="));
    switch (ts) {
    case DS18B20_OK:              uart_put_fixed(t_x10, 1); uart_putc('C'); break;
    case DS18B20_ERR_NO_PRESENCE: uart_puts_P(PSTR("noDS")); break;
    case DS18B20_ERR_CRC:         uart_puts_P(PSTR("crcErr")); break;
    case DS18B20_PENDING:
    default:                      uart_puts_P(PSTR("--")); break;
    }
    uart_puts_P(PSTR(" F="));     uart_put_u32(hz);
    uart_puts_P(PSTR("Hz KEY="));  uart_putc(pins_key_level() ? '1' : '0');
    uart_puts_P(PSTR(" TXREQ="));  uart_putc(pins_txreq_active() ? '1' : '0');
    uart_puts_P(PSTR(" INT0="));   uart_put_u32(edges);
    uart_puts_P(PSTR(" LPF="));    uart_puts_P(lpf_name_P(s_hwt.lpf));
    uart_puts_P(PSTR(" D4="));     uart_putc(pins_txen_get() ? '1' : '0');
    uart_puts_P(PSTR(" fan="));    uart_putc(pins_fan_get() ? '1' : '0');
    uart_newline();
}

int main(void)
{
    /* Pins are already in the safe state (startup.c, .init3). */
    timebase_init();
    uart_init();
    adc_init();
    freq_init();
    i2c_init();
    ds18b20_init();
    int0_init();
    wdt_enable(HWT_WDT_TIMEOUT);
    sei();

    s_hwt.report = true;
    s_hwt.report_t0_ms = timebase_ms();

    print_help();
    print_reset_cause(startup_reset_flags());

    for (;;) {
        wdt_reset();

        int16_t c = uart_getc();
        if (c >= 0) {
            handle_command((char)c);
        }
        service_timers();
        ds18b20_service();

        if (s_hwt.report && timebase_elapsed(s_hwt.report_t0_ms, HWT_REPORT_MS)) {
            s_hwt.report_t0_ms += HWT_REPORT_MS;
            print_report();
        }
    }
}
