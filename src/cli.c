/*
 * cli.c — parsing and running UART text commands.
 *
 * A line accumulates in a buffer until CR/LF; an overlong one is dropped
 * entirely (protection against line noise). EEPROM writes (config_set,
 * calib_save) are allowed only when idle (rf_switch_idle()), so that the
 * blocking write does not delay the reaction to a TX request.
 */
#include "cli.h"
#include "band.h"
#include "calib.h"
#include "config.h"
#include "faultlog.h"
#include "freq.h"
#include "meter.h"
#include "pins.h"
#include "protect.h"
#include "rf_switch.h"
#include "timebase.h"
#include "uart.h"
#include "version.h"

#include <avr/pgmspace.h>
#include <stdint.h>
#include <string.h>

/** Below this forward voltage there is no "live" carrier — use the value of
 *  the last transmission. */
#define CALIB_LIVE_MIN_MV  30u

/** The longest command is "cal default" / "cal vsup 13800"; 32 with margin. */
#define CLI_LINE_MAX   32u

static char    s_line[CLI_LINE_MAX];
static uint8_t s_len;
static bool    s_overflow;
static bool    s_after_cr;        /* previous byte was CR: an LF right after it is CRLF */
static bool    s_meter;
static uint16_t s_tele_ms;        /* telemetry period, 0 — off */
static uint32_t s_tele_t0;

/** Telemetry period limits, ms. At 100 ms a ~130-byte line takes
 *  ~34 ms at 38400, leaving room for command replies. */
#define CLI_TELE_MIN_MS      100u
#define CLI_TELE_MAX_MS      10000u
#define CLI_TELE_DEFAULT_MS  500u
/** A telemetry line is printed only if this much room is free in the UART
 *  queue: then uart_putc() does not wait and the main loop is not delayed. */
#define CLI_TELE_LINE_MAX    140u

/* ---- Output --------------------------------------------------------------- */


static void put_swr(uint16_t x100)
{
    if (x100 >= METER_SWR_MAX_X100) {
        uart_puts_P(PSTR("--"));
    } else {
        uart_put_fixed(x100, 2);
    }
}

static const char *lpf_name_P(lpf_t l)
{
    switch (l) {
    case LPF_15_10M: return PSTR("15-10m");
    case LPF_30_17M: return PSTR("30-17m");
    case LPF_40M:    return PSTR("60-40m");
    case LPF_80M:    return PSTR("80m");
    case LPF_NONE:
    case LPF_COUNT:
    default:         return PSTR("--");
    }
}

static void print_errors(uint8_t e)
{
    if (e == 0u)                  uart_puts_P(PSTR(" none"));
    if (e & PROT_OVERTEMP)        uart_puts_P(PSTR(" OVERTEMP"));
    if (e & PROT_TEMP_SENSOR)     uart_puts_P(PSTR(" TEMP_SENSOR"));
    if (e & PROT_SUPPLY_LOW)      uart_puts_P(PSTR(" SUPPLY_LOW"));
    if (e & PROT_SUPPLY_HIGH)     uart_puts_P(PSTR(" SUPPLY_HIGH"));
    if (e & PROT_SWR)             uart_puts_P(PSTR(" SWR"));
    if (e & PROT_OVERPOWER)       uart_puts_P(PSTR(" OVERPOWER"));
    if (e & PROT_BAND)            uart_puts_P(PSTR(" BAND_MISMATCH"));
    if (e & PROT_TX_TIMEOUT)      uart_puts_P(PSTR(" TX_TIMEOUT"));
}


static void cmd_help(void)
{
    uart_puts_P(PSTR("ver s get set defaults tele meter reset bias log cal (see README)\r\n"));
}

/* ---- Number parsing ------------------------------------------------------- */

/** Unsigned integer; false on an empty string, garbage or 16-bit overflow. */
static bool parse_u16(const char *s, uint16_t *out)
{
    uint32_t v = 0;
    if (*s == '\0') return false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        v = v * 10u + (uint32_t)(*s - '0');
        if (v > UINT16_MAX) return false;
    }
    *out = (uint16_t)v;
    return true;
}

/** Watts with one decimal ("12", "12.5") -> 0.1 W. */
static bool parse_dw(const char *s, uint16_t *out)
{
    uint32_t v = 0;
    bool frac = false;
    uint8_t frac_digits = 0;
    if (*s == '\0') return false;
    for (; *s; s++) {
        if (*s == '.' && !frac) { frac = true; continue; }
        if (*s < '0' || *s > '9') return false;
        if (frac && ++frac_digits > 1u) return false;
        v = v * 10u + (uint32_t)(*s - '0');
        if (v > UINT16_MAX) return false;
    }
    if (!frac || frac_digits == 0u) v *= 10u;
    if (v == 0u || v > UINT16_MAX) return false;
    *out = (uint16_t)v;
    return true;
}

/* ---- Calibration ---------------------------------------------------------- */

static void cmd_cal_show(void)
{
    const calib_t *c = calib_get();
    uart_puts_P(PSTR("vref="));     uart_put_u32(c->vref_mv);
    uart_puts_P(PSTR("mV vsup_div=")); uart_put_fixed(c->vsup_div_x1000, 3);
    uart_newline();
    for (uint8_t k = 0; k < CALIB_CURVES; k++) {
        lpf_t l = (lpf_t)(k + 1u);
        uart_puts_P(lpf_name_P(l));
        uart_puts_P(PSTR(":"));
        if (c->curve[k].n_points == 0u) uart_puts_P(PSTR(" uncalibrated"));
        for (uint8_t i = 0; i < c->curve[k].n_points; i++) {
            uart_putc(' ');
            uart_put_u32(c->curve[k].points[i].mv);
            uart_puts_P(PSTR("mV="));
            uart_put_fixed(c->curve[k].points[i].dw, 1);
            uart_putc('W');
        }
        uart_newline();
    }
}

static void cmd_cal(char *args)
{
    char *sub = strtok(args, " ");
    char *arg = strtok(NULL, " ");
    uint16_t v;

    if (sub == NULL) {
        cmd_cal_show();
    } else if (strcmp_P(sub, PSTR("pwr")) == 0) {
        /* Voltage source: the carrier running now (TX or bypass with RF),
         * otherwise the last completed transmission (the power is entered afterwards). */
        lpf_t l = meter_lpf();
        uint16_t mv = meter_fwd_mv();
        bool from_last = false;
        if (rf_switch_state() != RFS_TX && mv < CALIB_LIVE_MIN_MV) {
            from_last = meter_last_tx(&mv, &l);
        }
        if (arg == NULL || !parse_dw(arg, &v)) {
            uart_puts_P(PSTR("usage: cal pwr <W>, e.g. cal pwr 12.5\r\n"));
        } else if (!calib_add_point(l, mv, v)) {
            uart_puts_P(PSTR("rejected: no carrier (Vf too low) or curve full\r\n"));
        } else {
            uart_puts_P(lpf_name_P(l));
            uart_puts_P(PSTR(": "));
            uart_put_u32(mv);
            uart_puts_P(PSTR("mV = "));
            uart_put_fixed(v, 1);
            uart_puts_P(from_last ? PSTR("W (from last carrier) added, cal save to keep\r\n")
                                  : PSTR("W (live) added, cal save to keep\r\n"));
        }
    } else if (strcmp_P(sub, PSTR("clear")) == 0) {
        bool all = (arg != NULL && strcmp_P(arg, PSTR("all")) == 0);
        calib_clear_points(all ? LPF_NONE : meter_lpf());
        uart_puts_P(all ? PSTR("all curves cleared\r\n") : PSTR("curve cleared\r\n"));
    } else if (strcmp_P(sub, PSTR("vref")) == 0) {
        bool ok = (arg != NULL && parse_u16(arg, &v) && calib_set_vref(v));
        uart_puts_P(ok ? PSTR("vref set\r\n") : PSTR("usage: cal vref <mV> (4500..5500)\r\n"));
    } else if (strcmp_P(sub, PSTR("vsup")) == 0) {
        bool ok = (arg != NULL && parse_u16(arg, &v) &&
                   calib_set_supply(v, meter_supply_pin_mv()));
        uart_puts_P(ok ? PSTR("supply divider set\r\n")
                       : PSTR("usage: cal vsup <mV> (measured +13.8V)\r\n"));
    } else if (strcmp_P(sub, PSTR("save")) == 0) {
        if (!rf_switch_idle()) {
            uart_puts_P(PSTR("busy: save in RX\r\n"));
        } else {
            calib_save();
            uart_puts_P(PSTR("calibration saved\r\n"));
        }
    } else if (strcmp_P(sub, PSTR("default")) == 0) {
        calib_defaults();
        uart_puts_P(PSTR("defaults loaded (cal save to keep)\r\n"));
    } else {
        uart_puts_P(PSTR("unknown cal command\r\n"));
    }
}

/* ---- Other commands ------------------------------------------------------- */

void cli_set_meter(bool on)
{
    if (on && pins_txen_get()) {
        /* PA keyed (TX/HANG). As with the FN button: dropping D4 under the
         * transceiver's drive switches RELAY5 hot; only protections may. */
        uart_puts_P(PSTR("busy: meter mode in RX\r\n"));
        return;
    }
    s_meter = on;
    if (on) {
        protect_set_enabled(false);
        rf_switch_inhibit_set(RFS_INHIBIT_METER);
    } else {
        rf_switch_inhibit_clear(RFS_INHIBIT_METER);
        protect_set_enabled(true);
    }
    uart_puts_P(on ? PSTR("power meter mode: bypass, protections off\r\n")
                   : PSTR("amplifier mode\r\n"));
}

bool cli_meter(void)
{
    return s_meter;
}

/* ---- Settings (same as the menu) ------------------------------------------ */

static const uint16_t HANG_MS[CONFIG_HANG_STEP_COUNT] PROGMEM = CONFIG_HANG_STEPS_MS;
static const uint8_t  PWR_W[CONFIG_PWR_LIMIT_COUNT] PROGMEM = CONFIG_PWR_LIMITS_W;
static const uint16_t SWR_X100[CONFIG_SWR_LIMIT_COUNT] PROGMEM = CONFIG_SWR_LIMITS_X100;

/** Write settings (only when idle: the EEPROM write blocks the loop). */
static bool apply_cfg(const config_t *cfg)
{
    if (!rf_switch_idle()) {
        uart_puts_P(PSTR("busy: change settings in RX\r\n"));
        return false;
    }
    config_set(cfg);
    return true;
}

static const char *sound_name_P(uint8_t s)
{
    return (s == SOUND_OFF) ? PSTR("off") : (s == SOUND_ALERTS) ? PSTR("alerts") : PSTR("all");
}

static void cmd_get(void)
{
    const config_t *c = config_get();
    uart_puts_P(PSTR("band="));
    if (c->manual_band == BAND_NONE) uart_puts_P(PSTR("auto"));
    else                             uart_puts(band_name((band_t)c->manual_band));
    uart_puts_P(PSTR(" tx_timeout="));
    uart_put_u32(config_tx_timeout_ms() / 60000u);
    uart_puts_P(PSTR(" saver="));
    uart_put_u32(config_saver_ms() / 60000u);
    /* The menu value, not the quick switch: pa50top edits it from here. */
    uart_puts_P(PSTR(" hang="));       uart_put_u32(pgm_read_word(&HANG_MS[c->hang_idx]));
    uart_puts_P(PSTR(" peak="));
    if (c->peak_idx == 0u)                         uart_puts_P(PSTR("off"));
    else if (c->peak_idx >= CONFIG_PEAK_UNTIL_TX)  uart_puts_P(PSTR("tx"));
    else                                           uart_put_u32(c->peak_idx);
    uart_puts_P(PSTR(" pwr_limit="));  uart_put_u32(config_power_limit_mw() / 1000u);
    uart_puts_P(PSTR(" swr_limit="));  uart_put_fixed(config_swr_limit_x100() / 10u, 1);
    uart_puts_P(PSTR(" brightness=")); uart_put_u32(c->brightness + 1u);
    uart_puts_P(PSTR(" sound="));      uart_puts_P(sound_name_P(c->sound));
    uart_puts_P(PSTR(" lang="));       uart_puts_P(c->lang == LANG_RU ? PSTR("ru") : PSTR("en"));
    uart_newline();
}

static bool is_P(const char *s, const char *word_P)
{
    return s != NULL && strcmp_P(s, word_P) == 0;
}

/** set <key> <value>: parse, check, write. */
static void cmd_set(char *args)
{
    char *key = strtok(args, " ");
    char *val = strtok(NULL, " ");
    config_t c = *config_get();
    uint16_t v = 0;
    bool ok = false;

    if (key == NULL || val == NULL) {
        uart_puts_P(PSTR("usage: set <key> <value> (help)\r\n"));
        return;
    }
    if (is_P(key, PSTR("band"))) {
        /* auto, or a band name with or without the trailing m: 160, 40, 40m. */
        if (is_P(val, PSTR("auto"))) { c.manual_band = BAND_NONE; ok = true; }
        size_t n = strlen(val);
        for (uint8_t b = 1; b < BAND_COUNT; b++) {
            const char *nm = band_name((band_t)b);
            if (strncmp(val, nm, n) == 0 &&
                (nm[n] == '\0' || (nm[n] == 'm' && nm[n + 1] == '\0'))) {
                c.manual_band = b; ok = true;
            }
        }
    } else if (is_P(key, PSTR("tx_timeout"))) {
        static const uint8_t TXTO[CONFIG_TXTO_COUNT] PROGMEM = CONFIG_TXTO_STEPS_MIN;
        if (parse_u16(val, &v)) {
            for (uint8_t i = 0; i < CONFIG_TXTO_COUNT; i++) {
                if (pgm_read_byte(&TXTO[i]) == v) { c.txto_idx = i; ok = true; }
            }
        }
    } else if (is_P(key, PSTR("saver"))) {
        static const uint8_t SAVER[CONFIG_SAVER_COUNT] PROGMEM = CONFIG_SAVER_STEPS_MIN;
        if (parse_u16(val, &v)) {
            for (uint8_t i = 0; i < CONFIG_SAVER_COUNT; i++) {
                if (pgm_read_byte(&SAVER[i]) == v) { c.saver_idx = i; ok = true; }
            }
        }
    } else if (is_P(key, PSTR("hang"))) {
        if (parse_u16(val, &v)) {
            for (uint8_t i = 0; i < CONFIG_HANG_STEP_COUNT; i++) {
                if (pgm_read_word(&HANG_MS[i]) == v) { c.hang_idx = i; ok = true; }
            }
        }
    } else if (is_P(key, PSTR("peak"))) {
        if (is_P(val, PSTR("off")))     { c.peak_idx = 0; ok = true; }
        else if (is_P(val, PSTR("tx"))) { c.peak_idx = CONFIG_PEAK_UNTIL_TX; ok = true; }
        else if (parse_u16(val, &v) && v >= 1u && v < CONFIG_PEAK_UNTIL_TX) {
            c.peak_idx = (uint8_t)v; ok = true;
        }
    } else if (is_P(key, PSTR("pwr_limit"))) {
        if (parse_u16(val, &v)) {
            for (uint8_t i = 0; i < CONFIG_PWR_LIMIT_COUNT; i++) {
                if (pgm_read_byte(&PWR_W[i]) == v) { c.pwr_limit = i; ok = true; }
            }
        }
    } else if (is_P(key, PSTR("swr_limit"))) {
        if (parse_dw(val, &v)) {                       /* 0.1 -> «2.5» = 25 */
            for (uint8_t i = 0; i < CONFIG_SWR_LIMIT_COUNT; i++) {
                if (pgm_read_word(&SWR_X100[i]) == v * 10u) { c.swr_limit = i; ok = true; }
            }
        }
    } else if (is_P(key, PSTR("brightness"))) {
        if (parse_u16(val, &v) && v >= 1u && v <= CONFIG_BRIGHTNESS_COUNT) {
            c.brightness = (uint8_t)(v - 1u); ok = true;
        }
    } else if (is_P(key, PSTR("sound"))) {
        if (is_P(val, PSTR("off")))         { c.sound = SOUND_OFF;    ok = true; }
        else if (is_P(val, PSTR("alerts"))) { c.sound = SOUND_ALERTS; ok = true; }
        else if (is_P(val, PSTR("all")))    { c.sound = SOUND_ALL;    ok = true; }
    } else if (is_P(key, PSTR("lang"))) {
        if (is_P(val, PSTR("en")))      { c.lang = LANG_EN; ok = true; }
        else if (is_P(val, PSTR("ru"))) { c.lang = LANG_RU; ok = true; }
    } else {
        uart_puts_P(PSTR("unknown key (help)\r\n"));
        return;
    }
    if (!ok) {
        uart_puts_P(PSTR("bad value (help)\r\n"));
        return;
    }
    if (apply_cfg(&c)) {
        cmd_get();
    }
}

static void cmd_defaults(void)
{
    config_t c;
    config_defaults(&c);
    c.last_band = config_get()->last_band;
    if (apply_cfg(&c)) {
        uart_puts_P(PSTR("settings reset to defaults (calibration kept)\r\n"));
        cmd_get();
    }
}

/* ---- Fault log ------------------------------------------------------------ */

static void cmd_log(const char *arg)
{
    if (is_P(arg, PSTR("clear"))) {
        faultlog_clear();
        uart_puts_P(PSTR("log cleared\r\n"));
        return;
    }
    if (faultlog_count() == 0u) {
        uart_puts_P(PSTR("no faults\r\n"));
    }
    for (uint8_t i = 0; i < faultlog_count(); i++) {
        const faultlog_entry_t *e = faultlog_get(i);
        uart_put_u32(i + 1u);
        uart_puts_P(PSTR(":"));
        print_errors(e->cause);
        uart_puts_P(PSTR(" P="));    uart_put_fixed(e->v.p_dw, 1);
        uart_puts_P(PSTR("W SWR=")); put_swr(e->v.swr_x100);
        uart_puts_P(PSTR(" f="));    uart_put_u32(e->v.khz);
        uart_puts_P(PSTR("kHz T=")); uart_put_fixed(e->v.t_x10, 1);
        uart_newline();
    }
}

/* ---- Telemetry ------------------------------------------------------------ */

static void tele_line(void)
{
    uint32_t hz;
    (void)freq_read(&hz);
    int16_t t;
    bool t_ok = protect_temp_x10(&t);
    uint8_t err = protect_errors();
    rfs_state_t st = rf_switch_state();

    uart_puts_P(PSTR("TM ms="));  uart_put_u32(timebase_ms());
    uart_puts_P(PSTR(" st="));    uart_puts(rf_switch_state_name(st));
    uart_puts_P(PSTR(" mode="));
    uart_puts_P(err ? PSTR("ERR") : s_meter ? PSTR("BYP") : PSTR("AMP"));
    uart_puts_P(PSTR(" band="));  uart_puts(band_name(rf_switch_band()));
    uart_puts_P(PSTR(" khz="));
    uart_put_u32(meter_fwd_mv() >= RFS_MIN_VF_MV ? (hz + 500u) / 1000u : 0u);
    uart_puts_P(PSTR(" p="));
    if (calib_power_valid(meter_lpf())) uart_put_fixed((int32_t)((meter_fwd_mw() + 50u) / 100u), 1);
    else                                uart_puts_P(PSTR("--"));
    uart_puts_P(PSTR(" pr="));
    if (calib_power_valid(meter_lpf())) uart_put_fixed((int32_t)((meter_rev_mw() + 50u) / 100u), 1);
    else                                uart_puts_P(PSTR("--"));
    uart_puts_P(PSTR(" swr="));   put_swr(meter_swr_x100());
    uart_puts_P(PSTR(" vf="));    uart_put_u32(meter_fwd_mv());
    uart_puts_P(PSTR(" vr="));    uart_put_u32(meter_rev_mv());
    uart_puts_P(PSTR(" v="));     uart_put_fixed((meter_supply_mv() + 5u) / 10u, 2);
    uart_puts_P(PSTR(" t="));
    if (t_ok) uart_put_fixed(t, 1); else uart_puts_P(PSTR("--"));
    uart_puts_P(PSTR(" fan="));   uart_putc(pins_fan_get() ? '1' : '0');
    uart_puts_P(PSTR(" err="));   uart_put_hex8(err);
    uart_newline();
}

static void cmd_tele(char *arg)
{
    uint16_t v;
    if (arg == NULL) {
        uart_puts_P(PSTR("tele="));
        uart_put_u32(s_tele_ms);
        uart_puts_P(PSTR("ms (0 = off)\r\n"));
        return;
    }
    if (is_P(arg, PSTR("off"))) {
        s_tele_ms = 0;
    } else if (is_P(arg, PSTR("on"))) {
        s_tele_ms = CLI_TELE_DEFAULT_MS;
    } else if (parse_u16(arg, &v) && v >= CLI_TELE_MIN_MS && v <= CLI_TELE_MAX_MS) {
        s_tele_ms = v;
    } else {
        uart_puts_P(PSTR("usage: tele on|off|<100..10000 ms>\r\n"));
        return;
    }
    s_tele_t0 = timebase_ms();
    uart_puts_P(s_tele_ms ? PSTR("telemetry on\r\n") : PSTR("telemetry off\r\n"));
}


static void execute(char *line)
{
    char *cmd = strtok(line, " ");
    char *rest = strtok(NULL, "");
    if (cmd == NULL) {
        return;
    }
    if (strcmp_P(cmd, PSTR("help")) == 0) {
        cmd_help();
    } else if (strcmp_P(cmd, PSTR("status")) == 0 || strcmp_P(cmd, PSTR("s")) == 0) {
        tele_line();           /* state: same fields as telemetry */
        cmd_get();             /* settings */
    } else if (strcmp_P(cmd, PSTR("meter")) == 0) {
        if (is_P(rest, PSTR("on")))       cli_set_meter(true);
        else if (is_P(rest, PSTR("off"))) cli_set_meter(false);
        else                              cli_set_meter(!s_meter);
    } else if (strcmp_P(cmd, PSTR("get")) == 0) {
        cmd_get();
    } else if (strcmp_P(cmd, PSTR("set")) == 0) {
        char empty[1] = { '\0' };
        cmd_set(rest ? rest : empty);
    } else if (strcmp_P(cmd, PSTR("defaults")) == 0) {
        cmd_defaults();
    } else if (strcmp_P(cmd, PSTR("tele")) == 0) {
        cmd_tele(rest);
    } else if (strcmp_P(cmd, PSTR("log")) == 0) {
        cmd_log(rest);
    } else if (strcmp_P(cmd, PSTR("ver")) == 0) {
        uart_puts_P(PSTR("Micro PA50 fw " FW_VERSION " by enthru\r\n"));
    } else if (strcmp_P(cmd, PSTR("reset")) == 0) {
        uart_puts_P(protect_reset() ? PSTR("errors cleared\r\n") : PSTR("cannot clear yet:"));
        if (protect_errors()) { print_errors(protect_errors()); uart_newline(); }
    } else if (strcmp_P(cmd, PSTR("bias")) == 0) {
        uart_puts_P(rf_switch_bias_mode(true)
            ? PSTR("BIAS MODE: TX without RF, max 60 s. DUMMY LOAD! Enter exits.\r\n")
            : PSTR("bias refused: only in RX, no errors, no TX request\r\n"));
    } else if (strcmp_P(cmd, PSTR("cal")) == 0) {
        char empty[1] = { '\0' };
        cmd_cal(rest ? rest : empty);
    } else {
        uart_puts_P(PSTR("unknown command, try help\r\n"));
    }
}

void cli_init(void)
{
    s_len = 0;
    s_overflow = false;
}

void cli_service(void)
{
    if (s_tele_ms && timebase_elapsed(s_tele_t0, s_tele_ms) &&
        uart_tx_free() >= CLI_TELE_LINE_MAX) {
        s_tele_t0 += s_tele_ms;
        if (timebase_elapsed(s_tele_t0, s_tele_ms)) {
            s_tele_t0 = timebase_ms();     /* fell behind (buffer was busy) — no catching up */
        }
        tele_line();
    }

    int16_t c;
    while ((c = uart_getc()) >= 0) {
        /* The LF of a CRLF line ending is not input of its own: otherwise the
         * LF after "bias\r" would end bias mode right away. */
        bool lf_of_crlf = (c == '\n' && s_after_cr);
        s_after_cr = (c == '\r');
        if (lf_of_crlf) {
            continue;
        }
        /* In bias mode any input exits immediately. */
        if (rf_switch_state() == RFS_BIAS) {
            (void)rf_switch_bias_mode(false);
            uart_puts_P(PSTR("bias mode off\r\n"));
            s_len = 0;
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (!s_overflow && s_len > 0u) {
                s_line[s_len] = '\0';
                execute(s_line);
            }
            s_len = 0;
            s_overflow = false;
        } else if (s_len < CLI_LINE_MAX - 1u) {
            s_line[s_len++] = (char)c;
        } else {
            s_overflow = true;
        }
    }
}
