/*
 * preview_ui.c — render every ui_view screen to PBM images (make preview).
 * Checks the layout on a PC before flashing: build/preview/<name>.pbm.
 */
#include "gfx.h"
#include "protect.h"
#include "ui_view.h"

#include <stdio.h>
#include <string.h>

uint8_t g_stub_eeprom[1024];   /* for config.c (EEPROM stub) */

static void render(const ui_model_t *m, const char *name)
{
    static uint8_t fb[GFX_PAGES][GFX_W];
    for (uint8_t p = 0; p < GFX_PAGES; p++) {
        ui_view_draw_page(m, p, fb[p]);
    }
    char path[128];
    snprintf(path, sizeof path, "build/preview/%s.pbm", name);
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); return; }
    fprintf(f, "P1\n%d %d\n", GFX_W, GFX_H);
    for (int y = 0; y < GFX_H; y++) {
        for (int x = 0; x < GFX_W; x++) {
            fputc((fb[y / 8][x] >> (y % 8)) & 1 ? '1' : '0', f);
        }
        fputc('\n', f);
    }
    fclose(f);
}

static void base(ui_model_t *m, uint8_t lang)
{
    memset(m, 0, sizeof *m);
    config_defaults(&m->cfg);
    m->lang = lang;
    m->cfg.lang = lang;
    m->view = UIV_MAIN;
    m->pwr_mw = 29300; m->pwr_valid = true;
    m->swr_x100 = 162; m->swr_valid = true;
    m->freq_hz = 21074000;
    m->vsup_mv = 13820;
    m->temp_x10 = 344; m->temp_ok = true;
    m->state = UIS_AMP;
    m->hang_ms = 300;
    m->band = BAND_15M;
    m->band_mode = BANDMODE_AUTO;
    m->fw_P = "19a29ab-dirty";
    m->vf_mv = 1234; m->vr_mv = 56;
}

int main(void)
{
    ui_model_t m;
    static const char *const LANG[] = { "en", "ru" };
    char n[64];
    for (uint8_t l = 0; l < LANG_COUNT; l++) {
#define OUT(s) (snprintf(n, sizeof n, "%s_%s", LANG[l], s), n)
        base(&m, l); m.view = UIV_SPLASH; render(&m, OUT("splash"));
        base(&m, l); m.tx = true; m.peak_on = true; render(&m, OUT("main_tx"));
        base(&m, l); m.pwr_mw = 0; m.swr_valid = false; m.state = UIS_BYP; m.freq_hz = 0;
                     m.hang_ms = 1500; m.band = BAND_NONE; m.temp_x10 = -52;
                     render(&m, OUT("main_byp"));
        base(&m, l); m.errors = PROT_SWR; m.state = UIS_ERR; m.blink = true;
                     m.swr_x100 = 1234; m.pwr_mw = 105000; m.hang_ms = 0;
                     render(&m, OUT("main_err"));
        base(&m, l); m.pwr_mw = 55200; m.pwr_warn = true; m.blink = true; m.tx = true;
                     render(&m, OUT("main_warn"));
        base(&m, l); m.view = UIV_MENU; m.menu_sel = 4; m.menu_top = 1; render(&m, OUT("menu_limits"));
        base(&m, l); m.hold_px = 70; m.pwr_valid = false; render(&m, OUT("main_hold"));
        base(&m, l); m.view = UIV_MENU; m.menu_sel = 2; render(&m, OUT("menu"));
        base(&m, l); m.view = UIV_MENU; m.menu_sel = 8; m.menu_top = 5; render(&m, OUT("menu_scroll"));
        base(&m, l); m.view = UIV_MENU; m.menu_sel = 1; m.editing = true; m.cfg.hang_idx = 7;
                     render(&m, OUT("menu_edit"));
        base(&m, l); m.view = UIV_MENU; m.menu_sel = 4; m.msg = UIMSG_SAVED; render(&m, OUT("menu_msg"));
        base(&m, l); m.view = UIV_BIAS_ASK; render(&m, OUT("bias_ask"));
        base(&m, l); m.view = UIV_BIAS; m.bias_left_s = 47; m.tx = true; render(&m, OUT("bias"));
        base(&m, l); m.view = UIV_INFO; m.fan = true; render(&m, OUT("info"));
        base(&m, l); m.view = UIV_RESET_ASK; render(&m, OUT("reset_ask"));
    }
    return 0;
}
