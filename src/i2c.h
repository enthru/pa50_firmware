/*
 * i2c.h — TWI master (PC4 SDA, PC5 SCL) for the display board on connector U10.
 *
 * Every operation has a timeout: if the bus hangs or the device is absent,
 * the function returns an error instead of spinning forever.
 */
#ifndef I2C_H
#define I2C_H

#include <stdbool.h>
#include <stdint.h>

/** SCL frequency, Hz. 100 kHz standard mode: there are no visible SDA/SCL
 *  pull-ups on the main board, and it is unknown whether the display board has them. */
#define I2C_SCL_HZ   100000UL

typedef enum {
    I2C_OK = 0,
    I2C_ERR_TIMEOUT,     /* TWI hardware did not respond in time */
    I2C_ERR_NACK,        /* address or byte not acknowledged */
    I2C_ERR_BUS          /* unexpected status (lost arbitration etc.) */
} i2c_status_t;

/** Set up TWI. Enables the internal PC4/PC5 pull-ups (~35 kOhm) as a
 *  fallback in case there are no external ones; external pull-ups override them. */
void i2c_init(void);

/** START + address (7 bit) for writing. */
i2c_status_t i2c_start_write(uint8_t addr7);
i2c_status_t i2c_write(uint8_t byte);
void i2c_stop(void);

/** Check whether a device answers at addr7 (START, address, STOP). */
bool i2c_probe(uint8_t addr7);

#endif
