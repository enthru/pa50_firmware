# Makefile — Micro PA50 rev 2.7.5 firmware (ATmega328P, 16 MHz, no bootloader).
#
# Targets:
#   make            build (default APP=main — the amplifier firmware;
#                   APP=hwtest — hardware test, APP=oledprobe — display probe)
#   make size       flash/RAM usage
#   make backup     read the original flash/EEPROM/fuses/lock into backup/
#   make flash      flash over ISP; requires a backup
#   make fuses      write the fuses; requires a backup
#   make test       host-side logic tests (band, calib)
#   make preview    all screens into build/preview.png (on a PC, needs Pillow)
#   make font       regenerate src/font.c from tools/gen_font.py
#   make clean
#
# Tools: avr-gcc + avr-libc (brew tap osx-cross/avr), avrdude (brew).

APP      ?= main
MCU      := atmega328p
F_CPU    := 16000000UL

AVRDUDE_PART := m328p
# Default programmer: an Arduino Nano running tools/ArduinoISP
# (STK500v1 protocol, 19200 baud; SCK ~166 kHz, D10 -> target RESET).
# The port is found automatically among CH340/FTDI USB-UARTs; if several are
# connected (e.g. also a USB-UART on J1), set it explicitly: make ISP_PORT=/dev/cu.xxx
# Others: make PROGRAMMER=usbasp ...; a CH341A (-c ch341a) did not work on the
# development machine (USB errors, see README).
PROGRAMMER   ?= arduino_as_isp
ISP_PORT     ?= $(firstword $(wildcard /dev/cu.wchusbserial* /dev/cu.usbserial* /dev/ttyUSB*))
ISP_BAUD     ?= 19200
ifeq ($(PROGRAMMER),arduino_as_isp)
PROG_PORT_FLAGS := -P $(ISP_PORT) -b $(ISP_BAUD)
endif
# Extra avrdude options (e.g. -B for a USBasp).
PROG_FLAGS   ?=
AVRDUDE      := avrdude -c $(PROGRAMMER) -p $(AVRDUDE_PART) $(PROG_PORT_FLAGS) $(PROG_FLAGS)

# ---- Fuses ----------------------------------------------------------------
# LFUSE 0xF7: CKSEL = 0111 — full-swing crystal oscillator. The datasheet
#   recommends it for noisy environments — a 50 W RF stage runs right next
#   to it. SUT = 11 — the longest start-up delay (16K CK + 65 ms) for a
#   slowly rising supply. CKDIV8 and CKOUT unprogrammed: 16 MHz undivided,
#   PB0 free for RELAY3.
# HFUSE 0xD6 (factory value, left as is): SPIEN = 0 (ISP enabled),
#   EESAVE = 0 (EEPROM survives chip erase), BOOTSZ = 11, BOOTRST = 0 —
#   reset jumps to 0x7E00; there is no bootloader, the area is 0xFF and
#   execution runs on to 0x0000. Changing it to 0xD7 (BOOTRST = 1) would be
#   cleaner, but it was decided not to risk it: a bad hfuse write could set
#   RSTDISBL and disable ISP for good. Constraint: the firmware must not
#   occupy 0x7E00–0x7FFF (the last 512 bytes of flash).
# EFUSE 0xFC: BODLEVEL = 100 — reset at VCC < 4.3 V (typ.). At 16 MHz the
#   MCU is guaranteed to work from 4.5 V; below that it may misbehave.
LFUSE := 0xF7
HFUSE := 0xD6
EFUSE := 0xFC

SRCDIR   := src
BUILDDIR := build/$(APP)
BACKUPDIR := backup

COMMON_SRC := timebase.c buzzer.c freq.c uart.c adc.c i2c.c ds18b20.c startup.c
ifeq ($(APP),main)
APP_SRC := main.c band.c config.c rf_switch.c protect.c calib.c meter.c cli.c \
           oled.c gfx.c font.c ui_view.c ui.c faultlog.c
else ifeq ($(APP),hwtest)
APP_SRC := hwtest_main.c
else ifeq ($(APP),oledprobe)
APP_SRC := oledprobe_main.c
else
$(error Unknown application APP=$(APP))
endif

SRC  := $(addprefix $(SRCDIR)/,$(COMMON_SRC) $(APP_SRC))
OBJ  := $(patsubst $(SRCDIR)/%.c,$(BUILDDIR)/%.o,$(SRC))
DEP  := $(OBJ:.o=.d)
ELF  := $(BUILDDIR)/pa50_$(APP).elf
HEX  := $(BUILDDIR)/pa50_$(APP).hex

# Firmware version for the screen: build/<app>/version.h is rewritten only
# when git describe changes (otherwise ui.o would be rebuilt every time).
FW_VERSION := $(shell git describe --always --dirty 2>/dev/null || echo unknown)
$(shell mkdir -p $(BUILDDIR); echo '#define FW_VERSION "$(FW_VERSION)"' | cmp -s - $(BUILDDIR)/version.h || echo '#define FW_VERSION "$(FW_VERSION)"' > $(BUILDDIR)/version.h)

CC      := avr-gcc
OBJCOPY := avr-objcopy
SIZE    := avr-size

# Size options (also passed to the LTO link, where code generation happens).
OPT_FLAGS ?= -mcall-prologues -mrelax -fno-inline-small-functions \
             -fshort-enums -fno-split-wide-types -fno-move-loop-invariants
CFLAGS  := -mmcu=$(MCU) -DF_CPU=$(F_CPU) -std=c11 -Os $(OPT_FLAGS) -I$(BUILDDIR) \
           -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes \
           -Wmissing-prototypes -Wundef -Wdouble-promotion \
           -ffunction-sections -fdata-sections -flto \
           -MMD -MP
LDFLAGS := -mmcu=$(MCU) -Os $(OPT_FLAGS) -flto -Wl,--gc-sections -Wl,-Map=$(BUILDDIR)/pa50_$(APP).map

.PHONY: all size flash fuses backup clean test preview font

all: $(HEX) size

$(BUILDDIR)/%.o: $(SRCDIR)/%.c | $(BUILDDIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(ELF): $(OBJ)
	$(CC) $(LDFLAGS) $^ -o $@

# The reset vector points to 0x7E00 (BOOTRST = 0, see HFUSE): the firmware's
# code and data must end before it, otherwise after a reset execution would
# land in the middle of our code.
FLASH_APP_LIMIT := 32256
$(HEX): $(ELF)
	$(OBJCOPY) -O ihex -R .eeprom -R .fuse -R .lock $< $@
	@used=$$($(SIZE) -B $< | awk 'NR==2 {print $$1 + $$2}'); \
	if [ $$used -gt $(FLASH_APP_LIMIT) ]; then \
	  echo "ERROR: firmware is $$used bytes > $(FLASH_APP_LIMIT) (area 0x7E00 is occupied)"; \
	  rm -f $@; exit 1; fi

$(BUILDDIR):
	mkdir -p $@

size: $(ELF)
	$(SIZE) --format=avr --mcu=$(MCU) $< 2>/dev/null || $(SIZE) $<

# Backup of the factory firmware. Existing files are never overwritten.
# Everything is read TWICE into two temporary folders and accepted only if both
# reads match byte for byte: with a bad ISP contact avrdude does not notice
# corrupted data (seen in practice: with an unstable link flash read as garbage
# and the fuses as zeros). If lock bits LB1/LB2 are programmed, the flash read
# is not the firmware, and the chip must not be erased without thinking it over.
BACKUP_READS := $(BACKUPDIR)/.read1 $(BACKUPDIR)/.read2
backup:
	@if [ -e $(BACKUPDIR)/orig_flash.hex ]; then \
	  echo "backup/ already holds a copy — not overwriting"; exit 1; fi
	@rm -rf $(BACKUP_READS); mkdir -p $(BACKUP_READS)
	@for d in $(BACKUP_READS); do \
	  echo "== reading into $$d"; \
	  $(AVRDUDE) -q \
	    -U flash:r:$$d/orig_flash.hex:i \
	    -U eeprom:r:$$d/orig_eeprom.hex:i \
	    -U lfuse:r:$$d/orig_lfuse.txt:h \
	    -U hfuse:r:$$d/orig_hfuse.txt:h \
	    -U efuse:r:$$d/orig_efuse.txt:h \
	    -U lock:r:$$d/orig_lock.txt:h || { rm -rf $(BACKUP_READS); exit 1; }; \
	done
	@if ! diff -rq $(BACKUPDIR)/.read1 $(BACKUPDIR)/.read2; then \
	  echo "ERROR: the two reads differ — the ISP link is unstable, copy discarded."; \
	  rm -rf $(BACKUP_READS); exit 3; fi
	@mv $(BACKUPDIR)/.read1/* $(BACKUPDIR)/ && rm -rf $(BACKUP_READS)
	@echo "lfuse=$$(cat $(BACKUPDIR)/orig_lfuse.txt) hfuse=$$(cat $(BACKUPDIR)/orig_hfuse.txt)" \
	      "efuse=$$(cat $(BACKUPDIR)/orig_efuse.txt) lock=$$(cat $(BACKUPDIR)/orig_lock.txt)"
	@# LB2:LB1 (bits 1:0 of the lock byte), ATmega328P datasheet "Lock Bit Protection Modes":
	@#   11 — no protection; 10 — write disabled, READ ALLOWED (the copy is valid);
	@#   00 — write and read disabled (the flash/EEPROM copy is invalid).
	@lock=$$(cat $(BACKUPDIR)/orig_lock.txt); lb=$$(( lock & 0x03 )); \
	if [ $$lb -eq 0 ]; then \
	  echo "WARNING: LB mode 3 (lock=$$lock) — reading disabled, the flash/EEPROM copy is invalid."; \
	  echo "Do not erase anything; think it over first."; exit 2; \
	elif [ $$lb -ne 3 ]; then \
	  echo "Write-protected (LB mode 2, lock=$$lock), reading allowed — the copy is valid."; \
	  echo "Flashing needs a Chip Erase (avrdude does it itself), which clears the lock."; fi
	@echo "Both reads match, copy saved in $(BACKUPDIR)/"

$(BACKUPDIR)/orig_flash.hex:
	@echo "No backup of the factory firmware. First run: make backup"; exit 1

flash: $(HEX) $(BACKUPDIR)/orig_flash.hex
	$(AVRDUDE) -U flash:w:$(HEX):i

# hfuse is deliberately not written (see HFUSE above), only verified.
fuses: $(BACKUPDIR)/orig_flash.hex
	$(AVRDUDE) -U lfuse:w:$(LFUSE):m -U efuse:w:$(EFUSE):m -U hfuse:v:$(HFUSE):m

# Host-side logic tests (no hardware): pure modules built with the host compiler.
HOST_CC     ?= cc
HOST_CFLAGS := -std=c11 -O1 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes \
               -fsanitize=address,undefined -g -I$(SRCDIR)
test: build/test_band build/test_calib
	./build/test_band
	./build/test_calib

build/test_calib: tests/test_calib.c $(SRCDIR)/calib.c $(SRCDIR)/calib.h $(SRCDIR)/lpf.h
	@mkdir -p build
	$(HOST_CC) $(HOST_CFLAGS) -Itests/stubs -DF_CPU=16000000UL tests/test_calib.c $(SRCDIR)/calib.c -o $@

build/test_band: tests/test_band.c $(SRCDIR)/band.c $(SRCDIR)/band.h $(SRCDIR)/lpf.h
	@mkdir -p build
	$(HOST_CC) $(HOST_CFLAGS) tests/test_band.c $(SRCDIR)/band.c -o $@

# Screen preview: ui_view drawing built with the host compiler.
PREVIEW_SRC := tests/preview_ui.c $(addprefix $(SRCDIR)/,ui_view.c gfx.c font.c band.c config.c)
build/preview_ui: $(PREVIEW_SRC) $(wildcard $(SRCDIR)/*.h)
	@mkdir -p build
	$(HOST_CC) $(HOST_CFLAGS) -Itests/stubs -DF_CPU=16000000UL $(PREVIEW_SRC) -o $@
preview: build/preview_ui
	@rm -rf build/preview && mkdir -p build/preview
	./build/preview_ui
	python3 tools/preview_png.py build/preview build/preview.png
	@echo "build/preview.png"

font:
	python3 tools/gen_font.py

clean:
	rm -rf build

-include $(DEP)
