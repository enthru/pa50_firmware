/*
 * i2c.c — TWI driver polling the TWINT flag.
 *
 * Speed: SCL = F_CPU / (16 + 2 * TWBR * 4^TWPS). With TWPS = 0 and 100 kHz:
 *   TWBR = (16e6 / 1e5 - 16) / 2 = 72.
 * Waiting for TWINT is limited to I2C_WAIT_LOOPS iterations. One byte at
 * 100 kHz takes 90 us; a poll iteration is about 0.5 us, so 1000 iterations
 * ~ 0.5 ms is a 5x margin. Polling rather than interrupts: the display is
 * fed from the main loop in chunks, and driver simplicity matters more here.
 */
#include "i2c.h"

#include <avr/io.h>
#include <util/twi.h>

#define I2C_TWBR_VALUE   ((F_CPU / I2C_SCL_HZ - 16UL) / 2UL)
#define I2C_WAIT_LOOPS   1000u

_Static_assert(I2C_TWBR_VALUE <= 255UL, "TWBR does not fit in 8 bits");

static bool i2c_wait(void)
{
    for (uint16_t i = 0; i < I2C_WAIT_LOOPS; i++) {
        if (TWCR & _BV(TWINT)) {
            return true;
        }
    }
    return false;
}

void i2c_init(void)
{
    PORTC |= _BV(PC4) | _BV(PC5);    /* internal SDA/SCL pull-ups */
    TWSR = 0;                        /* TWPS = 0 (prescaler 1) */
    TWBR = (uint8_t)I2C_TWBR_VALUE;
    TWCR = _BV(TWEN);
}

i2c_status_t i2c_start_write(uint8_t addr7)
{
    TWCR = _BV(TWINT) | _BV(TWSTA) | _BV(TWEN);
    if (!i2c_wait()) {
        return I2C_ERR_TIMEOUT;
    }
    uint8_t st = TW_STATUS;
    if (st != TW_START && st != TW_REP_START) {
        return I2C_ERR_BUS;
    }
    TWDR = (uint8_t)(addr7 << 1);    /* R/W = 0 — write */
    TWCR = _BV(TWINT) | _BV(TWEN);
    if (!i2c_wait()) {
        return I2C_ERR_TIMEOUT;
    }
    st = TW_STATUS;
    if (st == TW_MT_SLA_ACK) {
        return I2C_OK;
    }
    return (st == TW_MT_SLA_NACK) ? I2C_ERR_NACK : I2C_ERR_BUS;
}

i2c_status_t i2c_write(uint8_t byte)
{
    TWDR = byte;
    TWCR = _BV(TWINT) | _BV(TWEN);
    if (!i2c_wait()) {
        return I2C_ERR_TIMEOUT;
    }
    uint8_t st = TW_STATUS;
    if (st == TW_MT_DATA_ACK) {
        return I2C_OK;
    }
    return (st == TW_MT_DATA_NACK) ? I2C_ERR_NACK : I2C_ERR_BUS;
}

void i2c_stop(void)
{
    TWCR = _BV(TWINT) | _BV(TWSTO) | _BV(TWEN);
    /* STOP is done by hardware; wait for TWSTO to clear, but not forever. */
    for (uint16_t i = 0; i < I2C_WAIT_LOOPS && (TWCR & _BV(TWSTO)); i++) {
    }
}

bool i2c_probe(uint8_t addr7)
{
    i2c_status_t st = i2c_start_write(addr7);
    i2c_stop();
    return st == I2C_OK;
}
