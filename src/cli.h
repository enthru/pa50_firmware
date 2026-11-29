/*
 * cli.h — text commands over UART (J1, 38400 8N1): state, settings,
 * calibration. A command is a line terminated by Enter (CR or LF).
 *
 * Full description of the commands and telemetry format — README, "UART".
 *
 * Commands:
 *   help, ver            command list, firmware version
 *   status (s)           one telemetry line plus get
 *   get                  all settings (as in the menu) as key=value
 *   set <key> <value>    change a setting and write it to EEPROM (when idle)
 *   defaults             default settings (calibration untouched)
 *   tele on|off|<ms>     periodic "TM ..." line (100..10000 ms)
 *   log [clear]          fault log, newest first (clear — delete it)
 *   meter [on|off]       power meter mode (no argument — toggle)
 *   reset                clear tripped protections
 *   bias                 bias adjust: TX without RF, ≤ 60 s, any input exits
 *   cal                  show calibration
 *   cal pwr <W>          curve point: a carrier of <W> (e.g. 12.5) — the one
 *                        running now or the last completed one (≥ 0.3 s)
 *   cal clear [all]      clear the curve of the current filter (all — every one)
 *   cal vref <mV>        actual +5V (AVCC) measured with a multimeter
 *   cal vsup <mV>        actual +13.8V supply measured with a multimeter
 *   cal save             write calibration to EEPROM
 *   cal default          nominal values (in RAM; cal save to keep)
 */
#ifndef CLI_H
#define CLI_H

#include <stdbool.h>

void cli_init(void);

/** Receive characters from UART and run completed lines. Non-blocking. */
void cli_service(void);

/** Power meter mode (toggled by the meter command or the button). Not
 *  turned on while the PA is keyed (D4 = 1): the request is refused. */
void cli_set_meter(bool on);
bool cli_meter(void);

#endif
