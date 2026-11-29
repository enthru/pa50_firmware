/*
 * main.c — Micro PA50 main firmware.
 *
 * Main loop without blocking delays: every module takes a short step.
 * Operations that block for a few ms (DS18B20 poll, EEPROM write)
 * run only when rf_switch_can_block().
 *
 * State is shown on the display (ui.c) and over UART (J1, 38400 8N1):
 * log of state machine transitions and protections, text commands — cli.h.
 */
#include "band.h"
#include "buzzer.h"
#include "calib.h"
#include "cli.h"
#include "config.h"
#include "ds18b20.h"
#include "faultlog.h"
#include "freq.h"
#include "meter.h"
#include "protect.h"
#include "rf_switch.h"
#include "startup.h"
#include "timebase.h"
#include "uart.h"
#include "ui.h"
#include "version.h"
#include "adc.h"

#include <avr/interrupt.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <avr/wdt.h>
#include <stdbool.h>

/** Watchdog. The longest loop steps: reading the DS18B20 scratchpad
 *  (~6 ms) and writing calibration to EEPROM — a ~142-byte block, ~3.4 ms per
 *  changed byte, worst case (first write) ~0.5 s. Writes happen only on
 *  command when idle (rf_switch_idle()); 1 s covers it with margin.
 *  On a hang the WDT resets the MCU, and .init3 (startup.c) sets
 *  D4 = 0 straight away. */
#define MAIN_WDT_TIMEOUT        WDTO_1S
/** The last band is written to EEPROM once it has not changed for this many
 *  ms: switching back and forth does not wear the EEPROM. */
#define MAIN_BAND_SAVE_DELAY_MS 5000u
/** Buzzer beep length on a protection trip, ms. */
#define MAIN_ALARM_BEEP_MS      500u

static rfs_state_t s_prev_state = RFS_STATE_COUNT;
static uint8_t     s_prev_errors;
static band_t      s_band_changed;
static uint32_t    s_band_changed_ms;
/* Peak forward power and the SWR at that power during a transmission — for the log. */
static uint32_t    s_tx_peak_mw;
static uint16_t    s_tx_peak_swr;

static void print_time(void)
{
    uart_putc('[');
    uart_put_fixed((int32_t)(timebase_ms() % 100000000UL), 3);
    uart_puts_P(PSTR("] "));
}

static void log_transition(rfs_state_t from, rfs_state_t to)
{
    print_time();
    uart_puts(rf_switch_state_name(from));
    uart_puts_P(PSTR(" -> "));
    uart_puts(rf_switch_state_name(to));
    if (from == RFS_TX && to != RFS_TX) {
        uart_puts_P(PSTR("  Pmax="));
        uart_put_fixed((int32_t)((s_tx_peak_mw + 50u) / 100u), 1);
        uart_puts_P(PSTR("W SWR="));
        if (s_tx_peak_swr >= METER_SWR_MAX_X100) uart_puts_P(PSTR("--"));
        else uart_put_fixed(s_tx_peak_swr, 2);
    }
    if (to == RFS_TX || to == RFS_LPF_SETTLE || to == RFS_NO_BAND) {
        uart_puts_P(PSTR("  f="));
        uart_put_u32(rf_switch_last_khz());
        uart_puts_P(PSTR("kHz Vf="));
        uart_put_u32(rf_switch_last_vf_mv());
        uart_puts_P(PSTR("mV band="));
        uart_puts(band_name(rf_switch_band()));
    }
    uart_newline();
}

/** Peak power during a transmission (smoothed values: display and log). */
static void track_tx_peak(rfs_state_t st)
{
    if (st != RFS_TX) {
        return;
    }
    if (s_prev_state != RFS_TX) {
        s_tx_peak_mw = 0;
        s_tx_peak_swr = 0;
    }
    uint32_t p = meter_fwd_mw_fast();     /* peak: unsmoothed, see ui.c peak_service */
    if (p > s_tx_peak_mw) {
        s_tx_peak_mw = p;
        s_tx_peak_swr = meter_swr_x100();
    }
}

static void service_protect_log(void)
{
    uint8_t err = protect_errors();
    if (err == s_prev_errors) {
        return;
    }
    print_time();
    uart_puts_P(PSTR("protection: 0x"));
    uart_put_hex8(err);
    uart_puts_P(PSTR(" (status for details)\r\n"));
    uint8_t added = (uint8_t)(err & (uint8_t)~s_prev_errors);
    if (added) {
        faultlog_add(added, protect_snapshot());
        if (config_get()->sound >= SOUND_ALERTS) {
            buzzer_beep(MAIN_ALARM_BEEP_MS, BUZZER_DRIVE_DC);
        }
    }
    s_prev_errors = err;
}

/** Deferred write of the last band to EEPROM. */
static void service_band_save(void)
{
    band_t b = rf_switch_band();
    if (b == BAND_NONE || b == (band_t)config_get()->last_band) {
        s_band_changed = b;
        return;
    }
    if (b != s_band_changed) {
        s_band_changed = b;
        s_band_changed_ms = timebase_ms();
        return;
    }
    if (rf_switch_idle() && timebase_elapsed(s_band_changed_ms, MAIN_BAND_SAVE_DELAY_MS)) {
        config_t cfg = *config_get();
        cfg.last_band = (uint8_t)b;
        config_set(&cfg);
    }
}

static void print_banner(void)
{
    uart_puts_P(PSTR("\r\nMicro PA50 fw " FW_VERSION " by enthru. Type help.\r\n"));
    print_time();
    uart_puts_P(PSTR("reset flags 0x"));
    uart_put_hex8(startup_reset_flags());
    uart_puts_P(PSTR(", start band "));
    uart_puts(band_name(rf_switch_band()));
    uart_newline();
    for (uint8_t l = 1; l < LPF_COUNT; l++) {
        if (!calib_power_valid((lpf_t)l)) {
            uart_puts_P(PSTR("WARNING: power not calibrated for some LPFs: "
                             "SWR/power protection inactive there (cal)\r\n"));
            break;
        }
    }
}

/** While a long UART reply waits for room in the queue (uart.h): RX/TX
 *  switching, metering and protections keep running, nothing that prints. */
void uart_wait_hook(void)
{
    rf_switch_service();
    meter_service();
    protect_service();
}

int main(void)
{
    /* Outputs are already safe: startup.c (.init3) — D4 = 0, relays off. */
    config_init();
    calib_init();
    faultlog_init();
    timebase_init();
    uart_init();
    adc_init();
    freq_init();
    ds18b20_init();
    rf_switch_init((band_t)config_get()->last_band);
    meter_init(band_lpf((band_t)config_get()->last_band));
    protect_init();
    cli_init();
    ui_init();
    wdt_enable(MAIN_WDT_TIMEOUT);
    sei();

    print_banner();

    for (;;) {
        wdt_reset();

        rf_switch_service();
        meter_service();
        protect_service();

        rfs_state_t st = rf_switch_state();
        track_tx_peak(st);
        if (st != s_prev_state) {
            log_transition(s_prev_state, st);
            s_prev_state = st;
        }
        service_protect_log();

        if (rf_switch_can_block()) {
            ds18b20_service();
            service_band_save();
            if (rf_switch_idle()) {
                faultlog_service();
            }
        }
        cli_service();
        ui_service();
    }
}
