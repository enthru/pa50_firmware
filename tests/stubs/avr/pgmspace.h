/* Stub for <avr/pgmspace.h> for host builds: flash is ordinary memory. */
#ifndef STUB_AVR_PGMSPACE_H
#define STUB_AVR_PGMSPACE_H
#include <stdint.h>
#include <string.h>
#define PROGMEM
#define PSTR(s) (s)
#define pgm_read_byte(p) (*(const uint8_t *)(p))
#define pgm_read_word(p) (*(const uint16_t *)(p))
#define pgm_read_ptr(p)  (*(const void *const *)(p))
#define strcpy_P strcpy
#define strlen_P strlen
#define strcmp_P strcmp
#endif
