#ifndef CC_UART_H
#define CC_UART_H

#include <stdbool.h>
#include <stdint.h>

/*
 * TI-84 Plus CE hardware UART (port 0xE000, memory-mapped at 0xF90000).
 * 16550-compatible register set with a 4-byte stride (WikiTI, CEmu).
 * Whether its pins reach the ESP32 on non-Python boards is UNVERIFIED.
 */

typedef struct {
    uint32_t overruns;
    uint32_t framing_errors;
    uint32_t parity_errors;
    uint32_t breaks;
    uint32_t tx_timeouts;
} uart_stats_t;

void  uart_set_divisor(uint16_t divisor);
uint16_t uart_get_divisor(void);

/* Scratch-register test. Does not change UART configuration. */
bool  uart_probe(void);

bool  uart_open_hw(bool loopback);
void  uart_close_hw(void);
bool  uart_is_open(void);

/* Sends 16 test bytes and checks they come back. Writes a result line
 * into out. internal=true uses MCR loopback (no pins involved);
 * internal=false uses the real pins and needs TX wired to RX.
 * Restores the previous open/closed state. */
bool  uart_loopback_test(bool internal, char *out, uint16_t cap);

/* For a multimeter: drive TX low then idle-high, half_ms each, `cycles`
 * times (via BREAK). Returns false if the UART does not respond. */
bool  uart_toggle_tx(uint8_t cycles, uint16_t half_ms);

const uart_stats_t *uart_stats(void);

#endif
