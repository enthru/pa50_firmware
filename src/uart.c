/*
 * uart.c — USART0 driver with ring buffers.
 *
 * Registers: UCSR0A.U2X0 = 1 (double speed: divider 8 instead of 16 —
 * smaller baud error), UBRR0 = F_CPU / (8 * BAUD) - 1 rounded,
 * UCSR0C = 8 bits, no parity, 1 stop bit.
 * Interrupts: USART_RX (byte received), USART_UDRE (transmit register empty —
 * enabled only while there is something to send).
 */
#include "uart.h"

#include <avr/interrupt.h>
#include <avr/io.h>
#include <util/atomic.h>

#define UART_UBRR   ((F_CPU + 4UL * UART_BAUD) / (8UL * UART_BAUD) - 1UL)

/* Buffer sizes are powers of two, so indices are masked without division.
 * TX 256 bytes (255 usable) holds a telemetry line (~130 bytes) plus a
 * command reply; RX 32 is ample for short text commands. */
#define UART_TX_SIZE  256u
#define UART_RX_SIZE  32u
#define UART_TX_MASK  (UART_TX_SIZE - 1u)
#define UART_RX_MASK  (UART_RX_SIZE - 1u)

_Static_assert((UART_TX_SIZE & UART_TX_MASK) == 0u, "UART_TX_SIZE: power of two");
_Static_assert((UART_RX_SIZE & UART_RX_MASK) == 0u, "UART_RX_SIZE: power of two");
_Static_assert(UART_TX_SIZE <= 256u && UART_RX_SIZE <= 256u, "indices are 8-bit");

static volatile uint8_t s_tx_buf[UART_TX_SIZE];
static volatile uint8_t s_tx_head;   /* written by main */
static volatile uint8_t s_tx_tail;   /* written by the ISR */
static volatile uint8_t s_rx_buf[UART_RX_SIZE];
static volatile uint8_t s_rx_head;   /* written by the ISR */
static volatile uint8_t s_rx_tail;   /* written by main */

void uart_init(void)
{
    UBRR0  = (uint16_t)UART_UBRR;
    UCSR0A = _BV(U2X0);
    UCSR0C = _BV(UCSZ01) | _BV(UCSZ00);
    UCSR0B = _BV(RXEN0) | _BV(TXEN0) | _BV(RXCIE0);
}

/* Default: nothing to do (diagnostic builds). */
__attribute__((weak)) void uart_wait_hook(void)
{
}

void uart_putc(char c)
{
    uint8_t next = (uint8_t)((s_tx_head + 1u) & UART_TX_MASK);
    while (next == s_tx_tail) {
        /* Buffer full: wait for the ISR. Interrupts are enabled here (called
         * only from main), so the wait is bounded; meanwhile the hook keeps
         * the safety-critical work going. */
        uart_wait_hook();
    }
    s_tx_buf[s_tx_head] = (uint8_t)c;
    s_tx_head = next;
    /* UCSR0B is in extended I/O space; |= compiles to lds/ori/sts and is
     * not atomic, and the UDRE ISR writes this register too. */
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        UCSR0B |= _BV(UDRIE0);
    }
}

uint8_t uart_tx_free(void)
{
    return (uint8_t)((s_tx_tail - s_tx_head - 1u) & UART_TX_MASK);
}

void uart_puts(const char *s)
{
    while (*s) {
        uart_putc(*s++);
    }
}

void uart_puts_P(const char *s_P)
{
    char c;
    while ((c = (char)pgm_read_byte(s_P++)) != '\0') {
        uart_putc(c);
    }
}

void uart_put_u32(uint32_t v)
{
    char buf[10];            /* 4294967295 — 10 digits */
    uint8_t n = 0;
    do {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n != 0u) {
        uart_putc(buf[--n]);
    }
}

void uart_put_i32(int32_t v)
{
    if (v < 0) {
        uart_putc('-');
        uart_put_u32((uint32_t)(-(v + 1)) + 1u);   /* no UB on INT32_MIN */
    } else {
        uart_put_u32((uint32_t)v);
    }
}

void uart_put_fixed(int32_t v, uint8_t decimals)
{
    uint32_t div = 1;
    for (uint8_t i = 0; i < decimals; i++) {
        div *= 10u;
    }
    uint32_t mag = (v < 0) ? (uint32_t)(-(v + 1)) + 1u : (uint32_t)v;
    if (v < 0) {
        uart_putc('-');
    }
    uart_put_u32(mag / div);
    if (decimals != 0u) {
        uart_putc('.');
        uint32_t frac = mag % div;
        for (uint32_t d = div / 10u; d != 0u; d /= 10u) {
            uart_putc((char)('0' + (frac / d) % 10u));
        }
    }
}

void uart_put_hex8(uint8_t v)
{
    static const char hex[] = "0123456789ABCDEF";
    uart_putc(hex[v >> 4]);
    uart_putc(hex[v & 0x0Fu]);
}

void uart_newline(void)
{
    uart_putc('\r');
    uart_putc('\n');
}

int16_t uart_getc(void)
{
    if (s_rx_tail == s_rx_head) {
        return -1;
    }
    uint8_t c = s_rx_buf[s_rx_tail];
    s_rx_tail = (uint8_t)((s_rx_tail + 1u) & UART_RX_MASK);
    return c;
}

ISR(USART_RX_vect)
{
    /* Error flags belong to the byte in UDR0 and are read BEFORE it. A byte
     * with a framing, overrun or parity error is dropped: a stream at another
     * baud rate (e.g. avrdude talking to the Nano at 19200 and reaching the
     * board's RX) almost always gives framing errors, and without this check
     * turns into random commands. */
    uint8_t err = UCSR0A & (uint8_t)(_BV(FE0) | _BV(DOR0) | _BV(UPE0));
    uint8_t c = UDR0;
    if (err != 0u) {
        return;
    }
    uint8_t next = (uint8_t)((s_rx_head + 1u) & UART_RX_MASK);
    if (next != s_rx_tail) {     /* on overflow the byte is dropped */
        s_rx_buf[s_rx_head] = c;
        s_rx_head = next;
    }
}

ISR(USART_UDRE_vect)
{
    if (s_tx_tail == s_tx_head) {
        UCSR0B &= (uint8_t)~_BV(UDRIE0);
        return;
    }
    UDR0 = s_tx_buf[s_tx_tail];
    s_tx_tail = (uint8_t)((s_tx_tail + 1u) & UART_TX_MASK);
}
