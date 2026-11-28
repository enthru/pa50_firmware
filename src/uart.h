/*
 * uart.h — USART0 on connector J1 (PD0 RXD, PD1 TXD), 38400 8N1.
 *
 * Interrupt-driven transmit and receive through ring buffers. DTR reset
 * (C72 -> RESET) is in hardware: opening the port with DTR asserted
 * restarts the MCU — this is expected and safe (RX after reset).
 */
#ifndef UART_H
#define UART_H

#include <avr/pgmspace.h>
#include <stdint.h>

/** Baud rate. 38400 with U2X = 1 and UBRR = 51 gives 0.2% error;
 *  115200 at 16 MHz would give 2.1% — marginal for cheap USB-UARTs. */
#define UART_BAUD   38400UL

void uart_init(void);

/** Queue a byte for transmission. If the buffer is full, waits until the ISR
 *  frees space (no longer than one byte time, ~260 us). */
void uart_putc(char c);
/** Called repeatedly while uart_putc() waits for room. A long reply (cal, log)
 *  does not fit the queue and would stall the main loop for tens of ms, with
 *  the PA possibly transmitting; the main firmware runs the state machine and
 *  protections from here. Must not print. Default: empty (weak). */
void uart_wait_hook(void);
void uart_puts(const char *s);
/** Free space in the transmit queue, bytes: a line this long goes out without
 *  waiting (for telemetry, which must not delay the main loop). */
uint8_t uart_tx_free(void);
/** String from flash (PSTR / PROGMEM). */
void uart_puts_P(const char *s_P);
void uart_put_u32(uint32_t v);
void uart_put_i32(int32_t v);
/** Fixed-point value v / 10^decimals, e.g. (1234, 2) -> "12.34". */
void uart_put_fixed(int32_t v, uint8_t decimals);
void uart_put_hex8(uint8_t v);
void uart_newline(void);

/** Received byte 0..255, or -1 if the queue is empty. Non-blocking. */
int16_t uart_getc(void);

#endif
