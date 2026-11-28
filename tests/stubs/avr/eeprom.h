/* Stub for <avr/eeprom.h> for host tests: EEPROM is an array in memory. */
#ifndef STUB_AVR_EEPROM_H
#define STUB_AVR_EEPROM_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
extern uint8_t g_stub_eeprom[1024];
static inline void eeprom_read_block(void *dst, const void *src, size_t n)
{ memcpy(dst, &g_stub_eeprom[(uintptr_t)src], n); }
static inline void eeprom_update_block(const void *src, void *dst, size_t n)
{ memcpy(&g_stub_eeprom[(uintptr_t)dst], src, n); }
#endif
