/*
 * ui.h — display, FN button and menu.
 *
 * Circuit: display board on connector U10 — SSD1306 (I2C, PC4/PC5) and the FN
 * button (PD3, active low, internal pull-up).
 *
 * Button ("click steps, hold selects"):
 *   main screen: click — clear a fault, without a fault — meter mode on/off;
 *                hold — menu; double click — next band (manual band only);
 *   menu list:   click — next item; hold — open;
 *                double click — exit;
 *   value:       click — next value; hold — save;
 *                double click — cancel.
 * While the menu is open the amplifier is in bypass (RFS_INHIBIT_MENU). After
 * 20 s without presses it returns to the main screen, unsaved changes are dropped.
 *
 * Display traffic goes in chunks (oled.h) and only when rf_switch_can_block():
 * it does not interfere with frequency measurement and relay switching.
 */
#ifndef UI_H
#define UI_H

/** Call after config_init() and rf_switch_init(). */
void ui_init(void);

/** Step: button, menu, next chunk of the frame. Call on every pass of the
 *  main loop; blocks for at most ~3.5 ms (or for the EEPROM write of
 *  settings when idle). */
void ui_service(void);

#endif
