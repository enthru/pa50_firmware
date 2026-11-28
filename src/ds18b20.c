/*
 * ds18b20.c — bit-banged 1-Wire and the DS18B20 polling state machine.
 *
 * Timing (DS18B20 datasheet, "1-Wire Signaling"; values with margin
 * inside the tolerances):
 *   reset:    line low for 480 us, release, after 70 us read the
 *             presence pulse (the sensor holds 0 for 60–240 us starting
 *             15–60 us later), then wait for the end of the 410 us window;
 *   write 1:  low for 6 us, release, 64 us to the end of the slot;
 *   write 0:  low for 60 us, release, 10 us recovery;
 *   read:     low for 6 us, release, read after 9 us (data valid
 *             up to 15 us from the falling edge), 55 us to the end of the slot.
 * Each bit slot runs with interrupts disabled (at most 70 us) so that an
 * ISR does not stretch the short intervals. Interrupts are enabled between
 * slots. The 480 us reset pulse does not disable interrupts: stretching the
 * low level is allowed (tRSTL has practically no maximum, datasheet:
 * 480 us min).
 */
#include "ds18b20.h"
#include "pins.h"
#include "timebase.h"

#include <avr/interrupt.h>
#include <util/atomic.h>
#include <util/crc16.h>
#include <util/delay.h>

#define OW_RESET_LOW_US        480
#define OW_PRESENCE_SAMPLE_US  70
#define OW_RESET_TAIL_US       410
#define OW_W1_LOW_US           6
#define OW_W1_TAIL_US          64
#define OW_W0_LOW_US           60
#define OW_W0_TAIL_US          10
#define OW_R_LOW_US            6
#define OW_R_SAMPLE_US         9
#define OW_R_TAIL_US           55

#define DS_CMD_SKIP_ROM        0xCCu
#define DS_CMD_CONVERT_T       0x44u
#define DS_CMD_READ_SCRATCH    0xBEu
#define DS_SCRATCH_LEN         9u     /* 8 data bytes + CRC */

/* Pause between measurement cycles, ms. The heatsink temperature changes
 * slowly (seconds); 1 s is enough and keeps the bus quiet. */
#define DS_PERIOD_MS           1000u

/* 12-bit result: 1 LSB = 1/16 °C. To tenths: t * 10 / 16. */
#define DS_LSB_PER_DEG         16
/* Temperature register after power-up: +85.0 °C. */
#define DS_POWER_ON_RAW        0x0550

typedef enum { DS_ST_IDLE, DS_ST_CONVERTING } ds_state_t;

static ds_state_t       s_state;
static uint32_t         s_t0_ms;
static int16_t          s_t_x10;
static ds18b20_status_t s_status = DS18B20_PENDING;
static uint8_t          s_seq;

static inline void ow_low(void)     { OW_DDR |= _BV(OW_BIT); }
static inline void ow_release(void) { OW_DDR &= (uint8_t)~_BV(OW_BIT); }
static inline bool ow_level(void)   { return (OW_PINR & _BV(OW_BIT)) != 0; }

/** Bus reset. @return true if a presence pulse was seen. */
static bool ow_reset(void)
{
    bool present;
    ow_low();
    _delay_us(OW_RESET_LOW_US);
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        ow_release();
        _delay_us(OW_PRESENCE_SAMPLE_US);
        present = !ow_level();
    }
    _delay_us(OW_RESET_TAIL_US);
    return present;
}

static void ow_write_bit(bool bit)
{
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        ow_low();
        if (bit) {
            _delay_us(OW_W1_LOW_US);
            ow_release();
            _delay_us(OW_W1_TAIL_US);
        } else {
            _delay_us(OW_W0_LOW_US);
            ow_release();
            _delay_us(OW_W0_TAIL_US);
        }
    }
}

static bool ow_read_bit(void)
{
    bool bit;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        ow_low();
        _delay_us(OW_R_LOW_US);
        ow_release();
        _delay_us(OW_R_SAMPLE_US);
        bit = ow_level();
        _delay_us(OW_R_TAIL_US);
    }
    return bit;
}

static void ow_write_byte(uint8_t b)
{
    for (uint8_t i = 0; i < 8u; i++) {     /* LSB first */
        ow_write_bit((b & 1u) != 0u);
        b >>= 1;
    }
}

static uint8_t ow_read_byte(void)
{
    uint8_t b = 0;
    for (uint8_t i = 0; i < 8u; i++) {
        b >>= 1;
        if (ow_read_bit()) {
            b |= 0x80u;
        }
    }
    return b;
}

void ds18b20_init(void)
{
    ow_release();
    s_state = DS_ST_IDLE;
    s_t0_ms = timebase_ms() - DS_PERIOD_MS;   /* first run right away */
}

/** Read the scratchpad and update s_t_x10 / s_status. */
static void ds_read_result(void)
{
    if (!ow_reset()) {
        s_status = DS18B20_ERR_NO_PRESENCE;
        return;
    }
    ow_write_byte(DS_CMD_SKIP_ROM);
    ow_write_byte(DS_CMD_READ_SCRATCH);

    uint8_t sp[DS_SCRATCH_LEN];
    uint8_t crc = 0;
    for (uint8_t i = 0; i < DS_SCRATCH_LEN; i++) {
        sp[i] = ow_read_byte();
        crc = _crc_ibutton_update(crc, sp[i]);   /* CRC-8 Maxim, x^8+x^5+x^4+1 */
    }
    /* CRC over all 9 bytes = 0 for good data. A bus stuck low gives all
     * zeros and CRC 0 as well — rejected separately by the configuration
     * byte (sp[4]: bits 0..4 are always 1). */
    if (crc != 0u || (sp[4] & 0x1Fu) != 0x1Fu) {
        s_status = DS18B20_ERR_CRC;
        return;
    }
    int16_t raw = (int16_t)(((uint16_t)sp[1] << 8) | sp[0]);
    /* 85.0 °C is the power-on value of the register: the sensor was reset
     * (e.g. by RF pickup) after Convert T and has not measured. A real
     * 85 °C is not lost — the heatsink trips at 70 °C on the way up. */
    if (raw == DS_POWER_ON_RAW) {
        s_status = DS18B20_ERR_CRC;
        return;
    }
    s_t_x10  = (int16_t)(((int32_t)raw * 10) / DS_LSB_PER_DEG);
    s_status = DS18B20_OK;
}

void ds18b20_service(void)
{
    switch (s_state) {
    case DS_ST_IDLE:
        if (!timebase_elapsed(s_t0_ms, DS_PERIOD_MS)) {
            break;
        }
        s_t0_ms = timebase_ms();
        if (!ow_reset()) {
            s_status = DS18B20_ERR_NO_PRESENCE;
            s_seq++;
            break;
        }
        ow_write_byte(DS_CMD_SKIP_ROM);
        ow_write_byte(DS_CMD_CONVERT_T);
        s_state = DS_ST_CONVERTING;
        break;

    case DS_ST_CONVERTING:
        if (!timebase_elapsed(s_t0_ms, DS18B20_CONV_MS)) {
            break;
        }
        ds_read_result();
        s_seq++;
        s_state = DS_ST_IDLE;
        break;

    default:
        s_state = DS_ST_IDLE;
        break;
    }
}

uint8_t ds18b20_seq(void)
{
    return s_seq;
}

ds18b20_status_t ds18b20_get(int16_t *t_x10)
{
    *t_x10 = s_t_x10;
    return s_status;
}
