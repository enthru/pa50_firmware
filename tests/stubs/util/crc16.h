/* Stub for <util/crc16.h>: same algorithm as avr-libc (polynomial 0xA001). */
#ifndef STUB_UTIL_CRC16_H
#define STUB_UTIL_CRC16_H
#include <stdint.h>
static inline uint16_t _crc16_update(uint16_t crc, uint8_t a)
{
    crc ^= a;
    for (int i = 0; i < 8; ++i)
        crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
    return crc;
}
#endif
