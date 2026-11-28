/*
 * ds18b20.h — temperature sensor U7 DS18B20 on line PB3 (1-Wire).
 *
 * Wiring: VDD = +5V (external supply, not parasitic), pull-up R31
 * 4.7 kOhm. One sensor on the bus, so addressing is SKIP ROM.
 * The line is shared with MOSI of ISP connector J3: data runs on it while
 * flashing, and the sensor ignores it (no reset pulse of the right length).
 *
 * Non-blocking: ds18b20_service() from the main loop starts a conversion
 * and collects the result DS18B20_CONV_MS later.
 */
#ifndef DS18B20_H
#define DS18B20_H

#include <stdbool.h>
#include <stdint.h>

/** Conversion time at 12-bit resolution, ms (datasheet: tCONV max 750). */
#define DS18B20_CONV_MS   750u

typedef enum {
    DS18B20_OK = 0,
    DS18B20_ERR_NO_PRESENCE,   /* sensor did not answer the reset */
    DS18B20_ERR_CRC,           /* bad scratchpad (CRC, stuck bus, power-on value) */
    DS18B20_PENDING            /* no result yet */
} ds18b20_status_t;

void ds18b20_init(void);

/** State machine step. Call often (every main loop pass).
 *  Blocks for at most ~6 ms per call (reading the 9-byte scratchpad). */
void ds18b20_service(void);

/** Last temperature in tenths of °C and the status of the last exchange.
 *  On an error *t_x10 keeps the last good value. */
ds18b20_status_t ds18b20_get(int16_t *t_x10);

/** Number of the last completed poll (successful or not), wraps around.
 *  Its change shows that ds18b20_get() has a new result — needed to count
 *  consecutive failures. */
uint8_t ds18b20_seq(void);

#endif
