/*
 * ui_view.c — drawing the screens from the model (ui_view.h), and the EN/RU texts.
 *
 * Main screen 128×64 (modelled on the factory one, docs/orig_screen.png):
 *
 *   x: 0          47        96        127
 *   y0 ┌───────────────────┬─────────┐
 *      │ PWR:29.3  (×2)    │ AMP     │ 1..16   state
 *      │                   ├─────────┤ 17
 *      │ SWR:1.62  (×2)    │ 300     │ 18..33  TX hang
 *      │                   ├─────────┤ 34
 *      │ FRQ:21.074MHz   P │ 15m     │ 35..50  frequency / band
 *   51 ├──────────┬────────┼─────────┤
 *      │ V:13.8V  │ T:34.4°│ AUTO    │ 52..62
 *   63 └──────────┴────────┴─────────┘
 *
 * Menu screens: title, rule, up to UI_MENU_ROWS lines, rule, hint.
 */
#include "ui_view.h"
#include "band.h"
#include "gfx.h"
#include "meter.h"
#include "protect.h"

#include <avr/pgmspace.h>
#include <string.h>

/* ---- Texts --------------------------------------------------------------------
 * Hints must fit in 128 pixels (21 characters; colon and period are narrow). */
#define UI_TEXTS(X) \
    X(T_MENU_TITLE,  "MENU - BYPASS",         "МЕНЮ - ОБХОД") \
    X(T_HINT_LIST,   "click:next hold:open",  "клик:далее держ:выбор") \
    X(T_HINT_EDIT,   "click:+ hold:ok 2x:esc", "клик:+ держ:ок 2х:отм") \
    X(T_HINT_BACK,   "click: back",           "клик: назад") \
    X(T_HINT_START,  "hold:start click:back", "держ:старт клик:назад") \
    X(T_HINT_RESET,  "hold:reset click:back", "держ:сброс клик:назад") \
    X(T_HINT_STOP,   "click: stop",           "клик: стоп") \
    X(T_IT_BAND,     "Band",                  "Диапазон") \
    X(T_IT_TXTO,     "TX timeout",            "Таймаут TX") \
    X(T_IT_SAVER,    "Screensaver",           "Заставка") \
    X(T_IT_LOG,      "Fault log",             "Журнал аварий") \
    X(T_MIN,         " min",                  " мин") \
    X(T_E_TOT,       "TX TIMEOUT",            "ДОЛГАЯ ПЕРЕДАЧА") \
    X(T_LOG_TITLE,   "FAULT LOG",             "ЖУРНАЛ АВАРИЙ") \
    X(T_LOG_EMPTY,   "No faults",             "Аварий нет") \
    X(T_MAN,         "MAN",                   "РУЧН") \
    X(T_IT_HANG,     "TX hang",               "Удерж. TX") \
    X(T_IT_PEAK,     "Peak hold",             "Пик мощн.") \
    X(T_IT_PWRLIM,   "Power limit",           "Порог мощн.") \
    X(T_IT_SWRLIM,   "SWR limit",             "Порог КСВ") \
    X(T_IT_BRIGHT,   "Brightness",            "Яркость") \
    X(T_IT_SOUND,    "Sound",                 "Звук") \
    X(T_IT_BIAS,     "Bias adjust",           "Ток покоя") \
    X(T_IT_INFO,     "Info",                  "Сведения") \
    X(T_IT_LANG,     "Language",              "Язык") \
    X(T_IT_RESET,    "Factory reset",         "Сброс настр.") \
    X(T_IT_EXIT,     "Exit",                  "Выход") \
    X(T_OFF,         "Off",                   "Выкл") \
    X(T_SND_ALL,     "All",                   "Все") \
    X(T_SND_ALERTS,  "Alerts",                "Тревоги") \
    X(T_W,           " W",                    " Вт") \
    X(T_UNTIL_TX,    "until TX",              "до TX") \
    X(T_MS,          "ms",                    "мс") \
    X(T_S,           "s",                     "с") \
    X(T_ST_AMP,      "AMP",                   "УСИЛ") \
    X(T_ST_BYP,      "BYP",                   "ОБХ") \
    X(T_ST_ERR,      "ERR",                   "АВАР") \
    X(T_E_TEMP,      "OVERHEAT",              "ПЕРЕГРЕВ") \
    X(T_E_SENSOR,    "TEMP SENSOR",           "ДАТЧИК ТЕМП.") \
    X(T_E_VLOW,      "LOW SUPPLY",            "ПИТАНИЕ НИЗК.") \
    X(T_E_VHIGH,     "HIGH SUPPLY",           "ПИТАНИЕ ВЫС.") \
    X(T_E_SWR,       "HIGH SWR",              "ВЫСОКИЙ КСВ") \
    X(T_E_POWER,     "OVERPOWER",             "ПЕРЕГРУЗКА") \
    X(T_E_BAND,      "LPF/FREQ",              "ФНЧ/ЧАСТОТА") \
    X(T_BIAS_TITLE,  "BIAS ADJUST",           "ТОК ПОКОЯ") \
    X(T_BIAS_L1,     "Dummy load on output!", "Нужна нагрузка 50 Ом!") \
    X(T_BIAS_L2,     "TX without RF, 60 s",   "TX без сигнала, 60 с") \
    X(T_BIAS_L3,     "Read PSU ammeter",      "Ток - по амперметру") \
    X(T_BIAS_RUN,    "TX on, no RF",          "TX вкл, без ВЧ") \
    X(T_INFO_TITLE,  "INFO",                  "СВЕДЕНИЯ") \
    X(T_RESET_TITLE, "FACTORY RESET",         "СБРОС НАСТРОЕК") \
    X(T_RESET_L1,    "All settings",          "Все настройки") \
    X(T_RESET_L2,    "to defaults.",          "по умолчанию.") \
    X(T_RESET_L3,    "Calibration is kept.",  "Калибровка останется.") \
    X(T_M_SAVED,     "Saved",                 "Сохранено") \
    X(T_M_CANCEL,    "Cancelled",             "Отменено") \
    X(T_M_RESET,     "Reset done",            "Сброшено") \
    X(T_M_REFUSED,   "Not possible now",      "Сейчас нельзя") \
    X(T_M_ERRKEPT,   "Still active",          "Не устранено") \
    X(T_SPLASH,      "firmware by enthru",    "прошивка: enthru")

#define X_ENUM(id, en, ru) id,
typedef enum { UI_TEXTS(X_ENUM) T_COUNT } txt_t;
#define X_STR(id, en, ru) static const char id##_EN[] PROGMEM = en; \
                          static const char id##_RU[] PROGMEM = ru;
UI_TEXTS(X_STR)
#define X_PTR(id, en, ru) { id##_EN, id##_RU },
static const char *const TXT[T_COUNT][LANG_COUNT] PROGMEM = { UI_TEXTS(X_PTR) };

static uint8_t s_lang;

static const char *txt(txt_t id)
{
    return (const char *)pgm_read_ptr(&TXT[id][s_lang]);
}

/* ---- Number formatting ---------------------------------------------------- */

/** Unsigned integer to string; @return pointer to the end (at '\0'). */
static char *put_u(char *p, uint32_t v)
{
    char tmp[10];
    uint8_t n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0u);
    while (n) {
        *p++ = tmp[--n];
    }
    *p = '\0';
    return p;
}

/** v / 10^dec in fixed point: (1234, 2) -> "12.34". */
static char *put_fixed(char *p, uint32_t v, uint8_t dec)
{
    uint32_t div = 1;
    for (uint8_t i = 0; i < dec; i++) div *= 10u;
    p = put_u(p, v / div);
    if (dec) {
        *p++ = '.';
        uint32_t f = v % div;
        for (uint32_t d = div / 10u; d > 0u; d /= 10u) {
            *p++ = (char)('0' + (f / d) % 10u);
        }
        *p = '\0';
    }
    return p;
}

static char *put_P(char *p, const char *s_P)
{
    strcpy_P(p, s_P);
    return p + strlen(p);
}

static char *put_s(char *p, const char *s)
{
    strcpy(p, s);
    return p + strlen(p);
}

static void fmt_power(char *p, uint32_t mw)
{
    uint32_t dw = (mw + 50u) / 100u;
    if (dw < 1000u) put_fixed(p, dw, 1);
    else            put_u(p, (dw + 5u) / 10u);
}

static void fmt_swr(char *p, const ui_model_t *m)
{
    if (!m->swr_valid)                          strcpy_P(p, PSTR("-.--"));
    else if (m->swr_x100 >= METER_SWR_MAX_X100) strcpy_P(p, PSTR("---"));
    else if (m->swr_x100 < 1000u)               put_fixed(p, m->swr_x100, 2);
    else if (m->swr_x100 < 10000u)              put_fixed(p, m->swr_x100 / 10u, 1);
    else                                        strcpy_P(p, PSTR("99+"));
}

/** TX hang time: "Off", "300", "1.5s" (compact — for the cell). */
static void fmt_hang(char *p, uint16_t ms, bool unit_ms)
{
    if (ms == 0u) {
        put_P(p, txt(T_OFF));
    } else if (ms < 1000u) {
        p = put_u(p, ms);
        if (unit_ms) put_P(p, txt(T_MS));
    } else {
        p = (ms % 1000u) ? put_fixed(p, ms / 100u, 1) : put_u(p, ms / 1000u);
        put_P(p, txt(T_S));
    }
}

static void fmt_temp(char *p, const ui_model_t *m)
{
    if (!m->temp_ok) {
        strcpy_P(p, PSTR("--"));
        return;
    }
    int16_t t = m->temp_x10;
    if (t < 0) {
        *p++ = '-';
        t = (int16_t)-t;
    }
    p = put_fixed(p, (uint16_t)t, 1);
    strcpy_P(p, PSTR("\xC2\xB0"));   /* ° */
}

/** "21.074" — frequency in MHz to the kHz. */
static char *put_mhz(char *p, uint32_t hz)
{
    return put_fixed(p, (hz + 500u) / 1000u, 3);
}

static const char *band_mode_P(uint8_t bm)
{
    switch (bm) {
    case BANDMODE_ICOM: return PSTR("ICOM");
    case BANDMODE_XGU:  return PSTR("X-GU");
    default:            return PSTR("AUTO");
    }
}

/* ---- Common elements ---------------------------------------------------------- */

static void text_center(int16_t x0, int16_t x1, int16_t y, const char *s, uint8_t scale)
{
    gfx_text((int16_t)((x0 + x1 + 1 - gfx_width(s, scale)) / 2), y, s, scale);
}

static void text_center_P(int16_t x0, int16_t x1, int16_t y, const char *s_P, uint8_t scale)
{
    gfx_text_P((int16_t)((x0 + x1 + 1 - gfx_width_P(s_P, scale)) / 2), y, s_P, scale);
}

static void clear_box(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
    gfx_fill(x0, y0, x1, y1);
    gfx_invert(x0, y0, x1, y1);
}

/** Line r (0..UI_MENU_ROWS-1) of the area under the title: top of its box. */
static int16_t row_y(uint8_t r)
{
    return (int16_t)(10 + 8 * r);
}

static void draw_title(txt_t id)
{
    text_center_P(0, GFX_W - 1, 0, txt(id), 1);
    gfx_hline(0, GFX_W - 1, 8);
}

static void draw_hint(txt_t id)
{
    gfx_hline(0, GFX_W - 1, 53);
    text_center_P(0, GFX_W - 1, 56, txt(id), 1);
}

static void draw_line_P(uint8_t r, const char *s_P)
{
    gfx_text_P(2, (int16_t)(row_y(r) + 1), s_P, 1);
}

static void draw_line(uint8_t r, const char *s)
{
    gfx_text(2, (int16_t)(row_y(r) + 1), s, 1);
}

/* ---- Main screen ---------------------------------------------------------------- */

static txt_t error_text(uint8_t e)
{
    if (e & PROT_TX_TIMEOUT)  return T_E_TOT;
    if (e & PROT_SWR)         return T_E_SWR;
    if (e & PROT_OVERPOWER)   return T_E_POWER;
    if (e & PROT_OVERTEMP)    return T_E_TEMP;
    if (e & PROT_BAND)        return T_E_BAND;
    if (e & PROT_SUPPLY_LOW)  return T_E_VLOW;
    if (e & PROT_SUPPLY_HIGH) return T_E_VHIGH;
    return T_E_SENSOR;
}

static void draw_main(const ui_model_t *m)
{
    char b[16];

    /* Frame and cells */
    gfx_rect(0, 0, GFX_W - 1, GFX_H - 1);
    gfx_vline(96, 0, GFX_H - 1);
    gfx_vline(47, 51, GFX_H - 1);
    gfx_hline(0, GFX_W - 1, 51);
    gfx_hline(96, GFX_W - 1, 17);
    gfx_hline(96, GFX_W - 1, 34);

    /* Power and SWR, large; values right-aligned */
    gfx_text_P(4, 2, PSTR("PWR:"), 2);
    if (m->pwr_valid) fmt_power(b, m->pwr_mw);
    else              strcpy_P(b, PSTR("---"));
    gfx_text((int16_t)(92 - gfx_width(b, 2)), 2, b, 2);
    if (m->pwr_warn && m->blink) {
        gfx_invert(1, 1, 95, 17);          /* close to the power limit */
    }

    gfx_text_P(4, 19, PSTR("SWR:"), 2);
    fmt_swr(b, m);
    gfx_text((int16_t)(92 - gfx_width(b, 2)), 19, b, 2);

    /* Frequency or fault */
    if (m->errors) {
        text_center_P(1, 95, 39, txt(error_text(m->errors)), 1);
        gfx_invert(1, 37, 95, 47);
    } else if (m->bars) {
        /* Power: 0..limit; SWR: 1.0..3.0 with a tick at the limit. */
        gfx_rect(3, 36, 92, 41);
        uint32_t pw = m->pwr_mw / 10u * 88u / ((uint32_t)m->pwr_limit_w * 100u);
        if (pw > 88u) pw = 88u;
        if (pw) gfx_fill(4, 37, (int16_t)(3 + pw), 40);
        gfx_rect(3, 44, 92, 49);
        uint16_t s = m->swr_valid ? m->swr_x100 : 100u;
        uint16_t sw = (s <= 100u) ? 0u : (s >= 300u) ? 88u : (uint16_t)((s - 100u) * 88u / 200u);
        if (sw) gfx_fill(4, 45, (int16_t)(3 + sw), 48);
        int16_t tx = (int16_t)(4 + (m->swr_limit_x100 - 100u) * 88u / 200u);
        gfx_vline(tx, 43, 50);
    } else {
        char *p = put_P(b, PSTR("FRQ:"));
        if (m->freq_hz) {
            p = put_mhz(p, m->freq_hz);
            put_P(p, PSTR("MHz"));
        } else {
            put_P(p, PSTR("--"));
        }
        gfx_text(4, 39, b, 1);
        if (m->peak_on) {
            gfx_text_P(87, 39, PSTR("P"), 1);
        }
    }

    /* Right column: state, hang time, band */
    txt_t st = (m->state == UIS_ERR) ? T_ST_ERR : (m->state == UIS_BYP) ? T_ST_BYP : T_ST_AMP;
    text_center_P(97, 126, 5, txt(st), 1);
    if ((m->state == UIS_AMP && m->tx) || (m->state == UIS_ERR && m->blink)) {
        gfx_invert(97, 1, 126, 16);
    }
    fmt_hang(b, m->hang_ms, false);
    text_center(97, 126, 22, b, 1);
    text_center(97, 126, 39, band_name((band_t)m->band), 1);

    /* Bottom line */
    char *p = put_P(b, PSTR("V:"));
    p = put_fixed(p, (m->vsup_mv + 50u) / 100u, 1);
    put_P(p, PSTR("V"));
    text_center(1, 46, 54, b, 1);
    p = put_P(b, PSTR("T:"));
    fmt_temp(p, m);
    text_center(48, 95, 54, b, 1);
    if (m->temp_warn && m->blink) {
        gfx_invert(48, 52, 95, 62);        /* heatsink close to the trip */
    }
    text_center_P(97, 126, 54, m->manual ? txt(T_MAN) : band_mode_P(m->band_mode), 1);
}

/* ---- Menu ----------------------------------------------------------------------- */

static const uint8_t ITEM_TEXT[UIM_COUNT] PROGMEM = {
    T_IT_BAND, T_IT_HANG, T_IT_PEAK, T_IT_PWRLIM, T_IT_SWRLIM, T_IT_TXTO, T_IT_BRIGHT, T_IT_SAVER,
    T_IT_SOUND, T_IT_BIAS, T_IT_LOG, T_IT_INFO, T_IT_LANG, T_IT_RESET, T_IT_EXIT
};

/** Value of an item into b; an empty string — the item has no value. */
static void item_value(char *b, const ui_model_t *m, uint8_t item)
{
    static const uint16_t HANG[CONFIG_HANG_STEP_COUNT] PROGMEM = CONFIG_HANG_STEPS_MS;
    static const uint8_t PWR[CONFIG_PWR_LIMIT_COUNT] PROGMEM = CONFIG_PWR_LIMITS_W;
    static const uint16_t SWR[CONFIG_SWR_LIMIT_COUNT] PROGMEM = CONFIG_SWR_LIMITS_X100;
    static const uint8_t SND[SOUND_COUNT] PROGMEM = { T_OFF, T_SND_ALERTS, T_SND_ALL };
    const config_t *c = &m->cfg;
    b[0] = '\0';
    switch (item) {
    case UIM_BAND:
        if (c->manual_band == BAND_NONE) strcpy_P(b, PSTR("AUTO"));
        else                             strcpy(b, band_name((band_t)c->manual_band));
        break;
    case UIM_TXTO:
    case UIM_SAVER: {
        static const uint8_t TXTO[CONFIG_TXTO_COUNT] PROGMEM = CONFIG_TXTO_STEPS_MIN;
        static const uint8_t SAVER[CONFIG_SAVER_COUNT] PROGMEM = CONFIG_SAVER_STEPS_MIN;
        uint8_t mn = (item == UIM_TXTO) ? pgm_read_byte(&TXTO[c->txto_idx])
                                        : pgm_read_byte(&SAVER[c->saver_idx]);
        if (mn == 0u) put_P(b, txt(T_OFF));
        else          put_P(put_u(b, mn), txt(T_MIN));
        break;
    }
    case UIM_HANG:       fmt_hang(b, pgm_read_word(&HANG[c->hang_idx]), true); break;
    case UIM_PEAK:
        if (c->peak_idx == 0u)      put_P(b, txt(T_OFF));
        else if (c->peak_idx >= 4u) put_P(b, txt(T_UNTIL_TX));
        else                        put_P(put_u(b, c->peak_idx), txt(T_S));
        break;
    case UIM_PWR_LIMIT:  put_P(put_u(b, pgm_read_byte(&PWR[c->pwr_limit])), txt(T_W)); break;
    case UIM_SWR_LIMIT:  put_fixed(b, pgm_read_word(&SWR[c->swr_limit]) / 10u, 1); break;
    case UIM_BRIGHTNESS: put_u(b, c->brightness + 1u); break;
    case UIM_SOUND:      put_P(b, txt((txt_t)pgm_read_byte(&SND[c->sound < SOUND_COUNT ? c->sound : 0u]))); break;
    case UIM_LANG:       strcpy_P(b, c->lang == LANG_RU ? PSTR("Русский") : PSTR("English")); break;
    case UIM_BIAS:
    case UIM_LOG:
    case UIM_INFO:
    case UIM_RESET:      strcpy_P(b, PSTR(">")); break;
    default:             break;
    }
}

static void draw_menu(const ui_model_t *m)
{
    char b[16];
    draw_title(T_MENU_TITLE);
    for (uint8_t r = 0; r < UI_MENU_ROWS; r++) {
        uint8_t item = (uint8_t)(m->menu_top + r);
        if (item >= UIM_COUNT) {
            break;
        }
        int16_t y = row_y(r);
        draw_line_P(r, txt((txt_t)pgm_read_byte(&ITEM_TEXT[item])));
        item_value(b, m, item);
        int16_t vx = (int16_t)(125 - gfx_width(b, 1));
        gfx_text(vx, (int16_t)(y + 1), b, 1);
        if (item == m->menu_sel) {
            if (m->editing) gfx_invert((int16_t)(vx - 2), y, GFX_W - 1, (int16_t)(y + 7));
            else            gfx_invert(0, y, GFX_W - 1, (int16_t)(y + 7));
        }
    }
    draw_hint(m->editing ? T_HINT_EDIT : T_HINT_LIST);
}

/* ---- Other screens --------------------------------------------------------------- */

static void draw_bias_ask(void)
{
    draw_title(T_BIAS_TITLE);
    draw_line_P(0, txt(T_BIAS_L1));
    draw_line_P(2, txt(T_BIAS_L2));
    draw_line_P(3, txt(T_BIAS_L3));
    draw_hint(T_HINT_START);
}

static void draw_bias(const ui_model_t *m)
{
    char b[16];
    draw_title(T_BIAS_TITLE);
    put_P(put_u(b, m->bias_left_s), txt(T_S));
    text_center(0, GFX_W - 1, 13, b, 2);
    text_center_P(0, GFX_W - 1, 32, txt(T_BIAS_RUN), 1);
    char *p = put_P(b, PSTR("V: "));
    p = put_fixed(p, (m->vsup_mv + 5u) / 10u, 2);
    put_P(p, PSTR(" V"));
    text_center(0, GFX_W - 1, 42, b, 1);
    draw_hint(T_HINT_STOP);
}

static void draw_info(const ui_model_t *m)
{
    char b[24];
    char *p;
    draw_title(T_INFO_TITLE);

    p = put_P(b, PSTR("fw "));
    put_P(p, m->fw_P);
    draw_line(0, b);

    p = put_P(b, PSTR("T "));
    fmt_temp(p, m);
    p = b + strlen(b);
    p = put_P(p, PSTR("  V "));
    p = put_fixed(p, (m->vsup_mv + 5u) / 10u, 2);
    put_P(p, m->fan ? PSTR(" fan") : PSTR(""));
    draw_line(1, b);

    p = put_P(b, PSTR("F "));
    p = m->freq_hz ? put_mhz(p, m->freq_hz) : put_P(p, PSTR("--"));
    p = put_P(p, PSTR(" MHz "));
    put_s(p, band_name((band_t)m->band));
    draw_line(2, b);

    p = put_P(b, PSTR("Vf "));
    p = put_u(p, m->vf_mv);
    p = put_P(p, PSTR(" Vr "));
    p = put_u(p, m->vr_mv);
    put_P(p, PSTR(" mV"));
    draw_line(3, b);

    p = put_P(b, PSTR("P "));
    if (m->pwr_valid) fmt_power(p, m->pwr_mw);
    else              strcpy_P(p, PSTR("uncal"));
    p = b + strlen(b);
    p = put_P(p, PSTR(" W  err "));
    static const char HEX[] PROGMEM = "0123456789ABCDEF";
    *p++ = (char)pgm_read_byte(&HEX[m->errors >> 4]);
    *p++ = (char)pgm_read_byte(&HEX[m->errors & 0x0Fu]);
    *p = '\0';
    draw_line(4, b);

    draw_hint(T_HINT_BACK);
}

/** Fault log line: "SWR 52W 2.8 14.07 34°". */
static void draw_log(const ui_model_t *m)
{
    static const char CODES[] PROGMEM = "TMPSNSVLOVHISWRPWRLPFTOT";
    /* Worst case "TMP 6554W 99.8 65.53 -3276°" + NUL = 29 bytes (log entries
     * are not range-checked; a cold SWR trip at SWR >= 10 already needs 25). */
    char b[32];
    draw_title(T_LOG_TITLE);
    if (m->log_n == 0u) {
        draw_line_P(0, txt(T_LOG_EMPTY));
    }
    for (uint8_t r = 0; r < m->log_n; r++) {
        const faultlog_entry_t *e = &m->log[r];
        uint8_t bit = 0;
        while (bit < 7u && !(e->cause & (1u << bit))) bit++;
        char *p = b;
        for (uint8_t i = 0; i < 3u; i++) *p++ = (char)pgm_read_byte(&CODES[bit * 3u + i]);
        *p++ = ' ';
        p = put_u(p, (e->v.p_dw + 5u) / 10u);
        p = put_P(p, PSTR("W "));
        /* SWR means nothing below ~2 W (same rule as the SWR protection). */
        p = (e->v.swr_x100 >= METER_SWR_MAX_X100 || e->v.p_dw < 20u) ? put_P(p, PSTR("--"))
                                                  : put_fixed(p, e->v.swr_x100 / 10u, 1);
        *p++ = ' ';
        p = e->v.khz ? put_fixed(p, e->v.khz / 10u, 2) : put_P(p, PSTR("--"));
        *p++ = ' ';
        int16_t t = e->v.t_x10 / 10;
        if (t < 0) { *p++ = '-'; t = (int16_t)-t; }
        p = put_u(p, (uint16_t)t);
        strcpy_P(p, PSTR("\xC2\xB0"));
        draw_line(r, b);
    }
    draw_hint(T_HINT_RESET);
}

/** Falling snow: odd flakes are single dots, even ones a small "+". */
static void draw_saver(const ui_model_t *m)
{
    for (uint8_t i = 0; i < UI_FLAKES; i++) {
        int16_t x = m->flake_x[i], y = m->flake_y[i];
        if (i & 1u) {
            gfx_fill(x, y, x, y);
        } else {
            gfx_hline((int16_t)(x - 1), (int16_t)(x + 1), y);
            gfx_vline(x, (int16_t)(y - 1), (int16_t)(y + 1));
        }
    }
}

static void draw_reset_ask(void)
{
    draw_title(T_RESET_TITLE);
    draw_line_P(0, txt(T_RESET_L1));
    draw_line_P(1, txt(T_RESET_L2));
    draw_line_P(3, txt(T_RESET_L3));
    draw_hint(T_HINT_RESET);
}

static void draw_splash(const ui_model_t *m)
{
    text_center_P(0, GFX_W - 1, 10, PSTR("Micro PA50"), 2);
    text_center_P(0, GFX_W - 1, 34, txt(T_SPLASH), 1);
    text_center_P(0, GFX_W - 1, 46, m->fw_P, 1);
}

static void draw_msg(uint8_t msg)
{
    static const uint8_t MSG_TEXT[UIMSG_COUNT] PROGMEM = {
        T_M_SAVED, T_M_SAVED, T_M_CANCEL, T_M_RESET, T_M_REFUSED, T_M_ERRKEPT
    };
    clear_box(10, 20, GFX_W - 11, 42);
    gfx_rect(11, 21, GFX_W - 12, 41);
    text_center_P(10, GFX_W - 11, 28, txt((txt_t)pgm_read_byte(&MSG_TEXT[msg])), 1);
}

void ui_view_draw_page(const ui_model_t *m, uint8_t page, uint8_t *buf)
{
    s_lang = (m->lang < LANG_COUNT) ? m->lang : LANG_EN;
    gfx_begin(buf, page);
    switch (m->view) {
    case UIV_SPLASH:    draw_splash(m);    break;
    case UIV_MENU:      draw_menu(m);      break;
    case UIV_BIAS_ASK:  draw_bias_ask();   break;
    case UIV_BIAS:      draw_bias(m);      break;
    case UIV_INFO:      draw_info(m);      break;
    case UIV_RESET_ASK: draw_reset_ask();  break;
    case UIV_LOG:       draw_log(m);       break;
    case UIV_SAVER:     draw_saver(m);     break;
    case UIV_MAIN:
    default:            draw_main(m);      break;
    }
    if (m->msg != UIMSG_NONE && m->msg < UIMSG_COUNT) {
        draw_msg(m->msg);
    }
    if (m->hold_px) {
        /* Button hold bar: grows up to the hold threshold. */
        clear_box(0, 61, GFX_W - 1, 63);
        gfx_fill(0, 61, (int16_t)(m->hold_px - 1), 63);
    }
}
