/*
 * ui_view.h — what the screen shows: the model (snapshot of values) and drawing.
 *
 * ui.c fills the model once at the start of a frame, then draws all
 * 8 pages from it — so digits spanning two pages do not "tear" when a value
 * changes mid-frame. Drawing is a pure function of the model (no access to
 * hardware or other modules), so it also builds on a PC:
 * make preview renders every screen to images.
 *
 * Texts in both languages are in ui_view.c (the UI_TEXTS table).
 */
#ifndef UI_VIEW_H
#define UI_VIEW_H

#include "config.h"
#include "faultlog.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    UIV_SPLASH = 0,   /* start-up splash: name and version */
    UIV_MAIN,         /* main screen */
    UIV_MENU,         /* menu list (and value editing) */
    UIV_BIAS_ASK,     /* bias adjust: warning, confirm by holding */
    UIV_BIAS,         /* bias adjust: running */
    UIV_INFO,         /* info */
    UIV_RESET_ASK,    /* settings reset: confirm by holding */
    UIV_LOG,          /* fault log */
    UIV_SAVER,        /* screensaver: falling snow */
    UIV_COUNT
} ui_view_t;

/** State cell on the main screen. */
typedef enum {
    UIS_AMP = 0,      /* amplifier in operation (inverted while transmitting) */
    UIS_BYP,          /* meter mode: permanent bypass */
    UIS_ERR           /* a protection tripped */
} ui_state_t;

/** Menu items, in screen order. */
typedef enum {
    UIM_BAND = 0,
    UIM_HANG,
    UIM_PEAK,
    UIM_PWR_LIMIT,
    UIM_SWR_LIMIT,
    UIM_TXTO,
    UIM_BRIGHTNESS,
    UIM_SAVER,
    UIM_SOUND,
    UIM_BIAS,
    UIM_LOG,
    UIM_INFO,
    UIM_LANG,
    UIM_RESET,
    UIM_EXIT,
    UIM_COUNT
} ui_menu_item_t;

/** Snowflakes on the screensaver. */
#define UI_FLAKES     16u

/** How many menu items are visible at once. */
#define UI_MENU_ROWS  5u

/** Short messages over the screen. */
typedef enum {
    UIMSG_NONE = 0,
    UIMSG_SAVED,
    UIMSG_CANCELLED,
    UIMSG_RESET_DONE,
    UIMSG_BIAS_REFUSED,
    UIMSG_ERR_KEPT,      /* the error cannot be cleared (e.g. still hot) */
    UIMSG_COUNT
} ui_msg_t;

typedef struct {
    uint8_t  view;          /* ui_view_t */
    uint8_t  lang;          /* lang_t: language to draw in */
    uint8_t  msg;           /* ui_msg_t over the screen, UIMSG_NONE — none */
    uint8_t  hold_px;       /* button hold bar at the bottom, 0..128 pixels */
    bool     blink;         /* blink phase (~2 Hz) */

    /* Main screen and info */
    uint32_t pwr_mw;        /* forward power (with peak hold) */
    uint16_t swr_x100;      /* SWR at that power */
    bool     pwr_valid;     /* a power curve exists for the current LPF */
    bool     swr_valid;     /* enough power for SWR to make sense */
    uint32_t freq_hz;       /* last reliably measured frequency, 0 — none */
    uint16_t vsup_mv;
    int16_t  temp_x10;
    bool     temp_ok;
    uint8_t  state;         /* ui_state_t */
    bool     tx;            /* PA keyed (TX/HANG/BIAS) */
    uint8_t  errors;        /* PROT_* mask */
    uint16_t hang_ms;       /* in effect (the quick switch shows as 1.5s) */
    uint8_t  band;          /* band_t */
    uint8_t  band_mode;     /* band_mode_t */
    bool     peak_on;
    bool     pwr_warn;      /* power close to the protection limit */
    bool     temp_warn;     /* heatsink close to the overheating trip */
    bool     manual;        /* manual band (no frequency measurement) */
    bool     bars;          /* show power/SWR bars instead of the frequency */
    uint8_t  pwr_limit_w;   /* power bar full scale */
    uint16_t swr_limit_x100;/* tick on the SWR bar */

    /* Menu */
    uint8_t  menu_sel;      /* ui_menu_item_t */
    uint8_t  menu_top;      /* first visible item */
    bool     editing;       /* the value of the selected item is being edited */
    config_t cfg;           /* item values (while editing — the edited copy) */

    /* Screensaver */
    uint8_t  flake_x[UI_FLAKES];
    uint8_t  flake_y[UI_FLAKES];

    /* Fault log: newest first */
    uint8_t  log_n;
    faultlog_entry_t log[UI_MENU_ROWS];

    /* Bias adjust */
    uint16_t bias_left_s;

    /* Info */
    const char *fw_P;       /* firmware version, string in flash */
    uint16_t vf_mv;
    uint16_t vr_mv;
    bool     fan;
} ui_model_t;

/** Draw page `page` (0..7) of the screen from the model into a GFX_W-byte buffer. */
void ui_view_draw_page(const ui_model_t *m, uint8_t page, uint8_t *buf);

#endif
