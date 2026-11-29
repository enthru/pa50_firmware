# pa50_firmware — alternative firmware for the Micro PA50

**English** · [Русский](README.ru.md)

Custom firmware for the **Micro PA50** HF power amplifier (csqwdy, board
rev 2.7.5, ATmega328P, 16 MHz). Plain avr-gcc + avr-libc: no Arduino
framework, no bootloader, flashed over ISP.

Author: enthru.

> **Warning.** This is firmware for a 50 W amplifier. A bug in it or a wrong
> setting can destroy the output transistor, the filters or your
> transceiver. Test into a dummy load with a wattmeter first, and only then
> on an antenna. Use at your own risk.

![Screens](docs/screens.png)

## Features

- Automatic RX/TX from the RF detector or PTT; TX hang time 0–3 s.
- Low-pass filter selected automatically from the input frequency, 160–10 m;
  outside the ham bands the amplifier stays in bypass. Or a band fixed in the
  menu, without measuring the frequency (works with any drive level).
- Forward/reflected power and SWR metering; point-by-point calibration, a
  separate curve for each of the 4 LPFs.
- Protections: SWR (limit 1.5 / 2 / 2.5), power (50 / 60 W), overheating,
  temperature sensor failure, supply outside 11.0–15.5 V, input frequency not
  matching the selected LPF, TX timeout (stuck PTT). Warnings when power
  reaches ≥ 90 % of the limit and when the heatsink reaches 60 °C.
- Fault log: the last 8 trips with power, SWR, frequency and temperature,
  kept in EEPROM.
- Fan controlled by temperature and after each transmission.
- SSD1306 128×64 display: main screen modelled on the factory one, menu in
  English and Russian, single FN button, power/SWR bars while transmitting,
  a falling-snow screensaver when idle (against OLED burn-in).
- Power meter mode: amplifier permanently in bypass, the bridge measures the
  transceiver's power and SWR.
- Bias adjust mode: the PA stage is keyed with no drive for up to 60 s.
- Control and telemetry over UART (J1, 38400 8N1): all settings,
  calibration, periodic status line.

## The amplifier

### Block diagram

```
RF IN ─┬─ RF detector Q11 ──────────────────► PD2 (TX request)
       ├─ limiter → U4 → U6 /16 ────────────► PD5/T1 (frequency counter)
       │
       └─ RELAY5 ─┬─ bypass ──────────────────────────┐
                  └─ RD70HUF2 stage → RELAY1..4 LPF ──┴─ bridge TR1 ─ RF OUT
                                                          │
                                          D16 → A1 (forward), D17 → A0 (reflected)
```

- **RELAY5** is the bypass relay. Released: input is connected straight to
  the output and the transceiver signal goes around the PA. Energised: the
  signal goes through the PA stage and the selected LPF. It is driven by pin
  D4 via Q14; the same D4 line also switches the +8 V bias supply
  (Q10 → Q12 → U1) and the TX LED, so relay and bias always switch together.
- **RELAY1–4** are the LPF relays (DPDT). The filters are wired in parallel
  and an energised relay connects its filter; with no relay on, the PA output
  is not connected to anything. The firmware switches them only while D4 is
  off and keys the PA only when the filter matches the measured frequency.
- **Bridge TR1** sits after RELAY5, so it measures power both through the
  amplifier and in bypass.
- **Frequency counter**: diode-limited input, U4 (Schmitt triggers) squares
  it up, U6 74HC4060 divides by 16, Timer1 counts the pulses.

### Filters

| Band | MHz | Filter |
|---|---|---|
| 160 m | 1.81–2.0 | RELAY4 (80 m) — **temporary**, 2nd harmonic not suppressed |
| 80 m | 3.5–4.0 | RELAY4 |
| 60 m | 5.25–5.45 | RELAY3 (40 m) |
| 40 m | 7.0–7.3 | RELAY3 |
| 30 / 20 / 17 m | 10.1–18.168 | RELAY2 |
| 15 / 12 / 10 m | 21.0–29.7 | RELAY1 |

### ATmega328P pins

| Signal | Pin | Circuit |
|---|---|---|
| Reflected / forward | PC0 / PC1 (A0 / A1) | detectors D17 / D16 of bridge TR1 |
| Band input | PC2 (A2) | J5.2, 10k/10k divider |
| +13.8 V supply | PC3 (A3) | 39k/10k divider |
| SDA / SCL | PC4 / PC5 | display board (U10) |
| RXD / TXD | PD0 / PD1 | J1 (UART) |
| TX request | PD2 (INT0) | PTT and RF detector Q11, active low |
| FN button | PD3 | U10.1, active low |
| TX | PD4 | RELAY5, +8 V bias, TX LED |
| Frequency counter | PD5 (T1) | U6 output Q4 (÷16) |
| LPF 15–10 / 30–17 m | PD6 / PD7 | RELAY1 / RELAY2 |
| LPF 40 / 80 m | PB0 / PB1 | RELAY3 / RELAY4 |
| Buzzer (active) | PB2 | Q13 |
| DS18B20 | PB3 | heatsink sensor (shared with MOSI) |
| Fan | PB4 | Q8 (shared with MISO) |

### Notes on the unit this was developed on

- The MCU is a **QFN-32** part (marked "M328P"); the schematic shows a
  28-pin one. Signature 1E 95 0F.
- Output stage: a single RD70HUF2 (push-pull) instead of two IRF530N.
- Relay K1 with the input attenuator has been removed; PB5 is held low.
- Fuses: lfuse 0xF7, hfuse 0xD6, efuse 0xFC (see `Makefile`).

## Operation

### Main screen

```
┌──────────────────┬──────┐
│ PWR:29.3         │ AMP  │  AMP — amplifier (inverted while transmitting), BYP — meter, ERR — fault
│ SWR:1.62         │ 300  │  TX hang time in effect, ms (1.5s with the quick switch)
│ FRQ:21.074MHz  P │ 15m  │  frequency (on a fault — its cause); P — peak hold on
├────────┬─────────┼──────┤
│ V:13.8V│ T:34.4° │ AUTO │  supply, heatsink temperature, band mode
└────────┴─────────┴──────┘
```

While a carrier is present, the FRQ line is replaced by two bars: power
(full scale = power limit) and SWR (1.0–3.0, with a tick at the SWR limit).
While power is near the limit (≥ 90 %) the PWR line blinks and a short
beep sounds; at ≥ 60 °C the T cell blinks and a beep sounds every 2 s.
`MAN` in the bottom-right cell means a manually fixed band.
After the screensaver delay (menu, default 5 min) with no transmission,
carrier, fault or button press, the main screen is replaced by falling snow;
the first press only wakes it up, any TX or fault ends it at once. If the power curve of the current LPF is not calibrated, power
shows `---` and SWR/power protection is inactive on that filter.

### FN button

| Where | Click | Hold (~0.8 s) | Double click | Triple click |
|---|---|---|---|---|
| Main screen | clear a fault; without a fault — power meter mode on/off | menu | with a fixed band — next band (160 → … → 10 → 160); in AUTO — quick hang switch | quick hang switch |
| Menu list | next item | open item | exit | — |
| Editing a value | next value | save | cancel | — |

Quick hang switch: the TX hang time changes from the menu value to 1.5 s
and back — for going from CW or digital modes to SSB without the menu. A tick
sounds; the hang cell on the main screen shows the time in effect. The
switch is not saved: after power-up the menu value applies again, and the
menu, `get` and `set hang` keep working with the menu value.
On the main screen a single click now acts about 0.2 s after release (the
firmware waits to see whether a second click follows).

While holding, a bar grows at the bottom and a tick sounds when the hold
registers. The amplifier is in bypass while the menu is open. After 20 s
without presses, or on a TX request (PTT or RF), the menu closes without
saving; the transmission then goes on as usual (frequency measured in bypass,
then TX). While the PA is transmitting, a click
or hold on the main screen is ignored (the bypass relay would switch under
the transceiver's drive); a double click still picks the next band, applied
after TX, and the quick hang switch works at once, also during the hang time.

### Menu

| Item | Values |
|---|---|
| Band | AUTO (by frequency) or a fixed band 160…10 m; with a fixed band a double click on the main screen steps to the next band |
| TX hang | Off, 100, 200, 300, 500, 750 ms, 1, 1.5, 2, 3 s (a triple click on the main screen switches to 1.5 s and back, see above) |
| Peak hold | Off, 1, 2, 3 s, until TX (until the next carrier starts) |
| Power limit | 50 / 60 W |
| SWR limit | 1.5 / 2.0 / 2.5 |
| TX timeout | Off, 1, 2, 3, 5, 10 min |
| Brightness | 1–4 |
| Screensaver | Off, 1, 3, 5, 10 min |
| Sound | All / Alerts (alarms only) / Off |
| Bias adjust | quiescent current: confirm by holding, then TX with no drive ≤ 60 s |
| Fault log | last trips (hold — clear) |
| Info | version, temperature, supply, frequency, detector voltages, errors |
| Language | English / Русский |
| Factory reset | default settings (calibration is kept) |
| Exit | leave the menu |

### Protections

| Protection | Condition | Reset |
|---|---|---|
| SWR | ≥ menu limit at P ≥ 5 W for more than 30 ms | button |
| Power | > menu limit for more than 100 ms | button |
| Overheating | ≥ 70 °C | button, after cooling below 55 °C |
| Temperature sensor | no reply for 3 s | button |
| Supply | outside 11.0–15.5 V for more than 200 ms | button |
| LPF / frequency | two consecutive 100 ms windows show another band | button |
| TX timeout | PA keyed continuously (TX + hang) longer than the menu setting | button |

On a trip the amplifier goes to bypass immediately, the screen shows ERR and
the cause, and the buzzer sounds. Protections are off in power meter mode
(the amplifier is in bypass anyway). Every trip is recorded in the fault log
(menu → Fault log, UART `log`): cause, forward power, SWR, frequency and
heatsink temperature at that moment. Fan: on ≥ 40 °C, off ≤ 35 °C, and for
30 s after every transmission.

### Sound

| Mode | What sounds |
|---|---|
| All | start-up tune, button hold tick, alarms |
| Alerts | protection trips, power near the limit, heatsink ≥ 60 °C |
| Off | nothing |

### Bias adjust

Menu → Bias adjust. **Dummy load on the output, nothing on the input.**
Holding the button keys the PA with no drive for 60 s (time left is shown);
read the current on the power supply's ammeter and turn the bias trimmer.
Any press, an input signal or a fault ends the mode. Same via the UART
command `bias`.

## UART

Connector J1, 38400 8N1. Opening the port with DTR asserted resets the MCU
(C72 to RESET) — this is expected. A command is a line terminated by Enter.

| Command | Action |
|---|---|
| `help` / `ver` | command list / version |
| `status` (`s`) | one telemetry line (`TM …`) plus `get` |
| `get` | all settings as one `key=value` line |
| `set <key> <value>` | change a setting (saved to EEPROM immediately) |
| `defaults` | default settings (calibration untouched) |
| `tele on` / `tele <ms>` / `tele off` | telemetry every 500 ms / 100–10000 ms / off |
| `meter` / `meter on` / `meter off` | power meter mode: toggle / on / off (not turned on while the PA is transmitting) |
| `reset` | clear a fault |
| `bias` | bias adjust (any input exits) |
| `log` / `log clear` | fault log, newest first / clear it |
| `cal …` | calibration, see below |

Settings and EEPROM writes are accepted only when idle (RX, no TX request).
The UART also carries an event log on its own: state machine transitions
(`RX -> TX`, with peak power and SWR at the end of a transmission) and
protection trips.

### Settings (`set`)

| Key | Values | Default |
|---|---|---|
| `band` | `auto`, or `160 80 60 40 30 20 17 15 12 10` (fixed band) | `auto` |
| `tx_timeout` | `0 1 2 3 5 10` (minutes, 0 = off) | `5` |
| `saver` | `0 1 3 5 10` (minutes, 0 = off) | `5` |
| `hang` | `0 100 200 300 500 750 1000 1500 2000 3000` (menu value; the quick switch is not shown) | `300` |
| `peak` | `off 1 2 3 tx` | `off` |
| `pwr_limit` | `50 60` | `60` |
| `swr_limit` | `1.5 2 2.5` | `2.5` |
| `brightness` | `1`–`4` | `3` |
| `sound` | `off alerts all` | `all` |
| `lang` | `en ru` | `en` |

### Telemetry

```
TM ms=123456 st=TX mode=AMP band=20m khz=14074 p=29.3 pr=0.4 swr=1.12 vf=1612 vr=230 v=13.82 t=34.4 fan=1 err=00
```

| Field | Meaning |
|---|---|
| `ms` | time since power-up, ms |
| `st` | `RX MEASURE LPF_SETTLE TX HANG NO_BAND INHIBIT BIAS` |
| `mode` | `AMP` / `BYP` (meter) / `ERR` |
| `band` | band of the selected LPF (`--` — none) |
| `khz` | input frequency, kHz (`0` — no signal or too weak) |
| `p` / `pr` | forward / reflected power, W (`--` — not calibrated) |
| `swr` | SWR (`--` — no signal or open) |
| `vf` / `vr` | detector voltages, mV |
| `v` | supply, V |
| `t` | heatsink temperature, °C (`--` — no sensor) |
| `fan` | fan 0/1 |
| `err` | hex: `01` overheat, `02` sensor, `04` supply low, `08` supply high, `10` SWR, `20` power, `40` LPF/frequency, `80` TX timeout |

A line is sent only if it fits into the UART buffer as a whole, so
telemetry never delays the amplifier.

### Calibration

| Command | Action |
|---|---|
| `cal` | show |
| `cal pwr <W>` | curve point: a carrier of this power (current one or the last ≥ 0.3 s) |
| `cal clear [all]` | clear the curve of the current LPF (or all) |
| `cal vref <mV>` | actual +5 V (ADC reference) measured with a multimeter |
| `cal vsup <mV>` | actual supply voltage measured with a multimeter |
| `cal save` / `cal default` | write to EEPROM / nominal values |

Power: one curve per LPF, up to 8 points, interpolated in amplitude (√P).
The bridge is symmetric, so SWR needs no separate calibration.

1. `meter on` — bypass, the transceiver sets the power.
2. On a band of the wanted LPF send a steady carrier, read the power on a
   reference wattmeter, enter `cal pwr <W>`. 3–5 points per filter, e.g.
   5, 15, 30, 50 W.
3. Repeat for the other LPFs, then `cal save` and `meter off`.

Do `cal vref` first (it changes all voltage readings), then `cal vsup`.

### pa50top — terminal dashboard

`host/pa50top` is a cross-platform (macOS / Linux / Windows) terminal
program in the style of `top`/`bottom` on top of the commands above: live
telemetry with charts, settings, power calibration, the fault log and a raw
console. No firmware changes are needed.

```sh
cd host/pa50top
cargo run --release              # first USB-UART found (CH340, FTDI, CP210x...)
cargo run --release -- /dev/cu.wchusbserial1410   # or COM3 on Windows
cargo run --release -- --demo    # built-in board simulator, no hardware
cargo run --release -- --list    # list serial ports
```

![pa50top](docs/pa50top.png)

| Tab | What |
|---|---|
| 1 Dashboard | state, band, frequency, forward power, SWR, supply, heatsink; charts of power (forward/reflected), SWR, temperature, supply and detector voltages with the protection limits; events |
| 2 Settings | every menu setting: ←/→ or a click picks a value, it is saved automatically; `D` — factory reset |
| 3 Calibration | live detector voltages and LPF, the four curves as a table and a chart; `m` meter mode, `a` add a point, `c`/`C` clear, `v` vref, `s` supply, `w` save |
| 4 Fault log | entries with the snapshot values, `x` clears the log |
| 5 Console | the UART log without telemetry lines and a command line |

Everywhere: `R` reset a fault, `M` meter mode, `B` bias mode (asks first),
`+`/`-` (or the mouse wheel) chart window 30 s … 30 min, `Space` pause,
`:` command line, `?` keys, `q` quit. Tabs, setting values and calibration
actions can be clicked. Settings are written a moment after the last change.
In the console `Enter` starts typing a command and `Esc` leaves the command
line. Terminals without 24-bit colour get a 256-colour palette.
Telemetry is requested at 250 ms (`--tele <ms>`) and again if it stops,
e.g. after the board was reset.

## Building and flashing

```sh
brew tap osx-cross/avr
brew install osx-cross/avr/avr-gcc avrdude

make                 # build/main/pa50_main.hex
make backup          # ONCE before the first flash: factory flash/EEPROM/fuses -> backup/
make fuses           # lfuse 0xF7, efuse 0xFC (hfuse 0xD6 is only verified)
make flash
make test            # host-side logic tests
make preview         # all screens as build/preview.png (needs Pillow)
```

`make flash` and `make fuses` refuse to run without `backup/orig_flash.hex`:
save the factory firmware first. `make backup` reads everything twice and
accepts the copy only if both reads match. The firmware must stay out of the
last 512 bytes of flash (hfuse 0xD6, BOOTRST); the Makefile checks this.

### Programmer

Default: an Arduino Nano running `tools/ArduinoISP` (the stock example with a
retry when entering programming mode). The Makefile finds the port itself;
with several USB-UARTs use `make ISP_PORT=/dev/cu.xxx flash`. Other
programmers: `make PROGRAMMER=usbasp flash`.

| Nano | J3 (ISP) |
|---|---|
| D12 | 1 MISO |
| D13 | 3 SCK |
| D11 | 4 MOSI |
| D10 | 5 RESET |
| GND | 6 GND |

Do not connect the Nano's 5 V to J3.2: the board runs from its own supply.
The first `make flash` after reconnecting sometimes reports "programmer is
not responding" — just retry.

### Diagnostic firmware

- `make APP=hwtest flash` — hardware test: relays one by one, fan, buzzer,
  sensors, frequency counter, I2C; telemetry and single-letter commands over
  UART (`h` for help). D4 is keyed only after typing `YES`, for 2 s.
- `make APP=oledprobe flash` — identifies the display controller
  (SSD1306 / SH1106).

## Limitations

- **Minimum drive on 10 m is ~0.4 W in AUTO.** Below that the frequency
  counter fails (from ~85 mV at the detector), and without a frequency the
  firmware does not key the amplifier. With a fixed band (menu → Band) any
  drive works — but then it is up to you to switch the band together with the
  transceiver; the LPF/frequency protection catches a mismatch only when the
  drive is strong enough to count the frequency.
- **160 m goes through the 80 m filter** — the 2nd harmonic is not suppressed.
- **Band mode ICOM / X-GU** is not implemented: Band input voltages have not
  been measured.
- Flash is ~96 % full.

## Source layout

| File | Purpose |
|---|---|
| `src/pins.h` | pin map; the only place that touches GPIO registers |
| `src/startup.c` | `.init3`: safe outputs right after reset |
| `src/rf_switch.c` | RX/TX state machine, LPF selection, bias mode |
| `src/band.c` | band table (host tests) |
| `src/meter.c`, `src/calib.c` | power, SWR, calibration (host tests) |
| `src/protect.c` | protections and fan; all thresholds in one place |
| `src/config.c` | settings in EEPROM with CRC |
| `src/faultlog.c` | fault log in EEPROM |
| `src/cli.c` | UART commands and telemetry |
| `src/ui.c`, `src/ui_view.c` | button, menu, screens, EN/RU texts |
| `src/oled.c`, `src/gfx.c`, `src/font.c` | SSD1306, page-wise drawing, 5×8 font with Cyrillic |
| `src/freq.c`, `src/adc.c`, `src/timebase.c` | frequency counter, ADC, 1 ms tick |
| `src/uart.c`, `src/i2c.c`, `src/ds18b20.c`, `src/buzzer.c` | drivers |
| `tools/gen_font.py` | font → `src/font.c` (`make font`) |
| `tools/uartlog.py` | UART log to a file, commands via a file |
| `host/pa50top/` | terminal dashboard (Rust), see "pa50top" |
