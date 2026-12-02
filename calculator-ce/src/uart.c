#include <stdio.h>
#include <string.h>
#include <sys/timers.h>
#include "config.h"
#include "transport.h"
#include "uart.h"

#define UART_BASE   0xF90000UL
#define UREG(off)   (*(volatile uint8_t *)(uintptr_t)(UART_BASE + (off)))

#define U_RBR_THR   UREG(0x00)  /* DLL when DLAB=1 */
#define U_IER       UREG(0x04)  /* DLM when DLAB=1 */
#define U_FCR       UREG(0x08)  /* write: FCR, read: IIR */
#define U_LCR       UREG(0x0C)
#define U_MCR       UREG(0x10)
#define U_LSR       UREG(0x14)
#define U_SCR       UREG(0x1C)
#define U_REV0      UREG(0x68)
#define U_REV1      UREG(0x6C)
#define U_REV2      UREG(0x70)

#define LCR_8N1     0x03u
#define LCR_BREAK   0x40u
#define LCR_DLAB    0x80u
#define MCR_LOOP    0x10u
#define FCR_ENABLE_AND_CLEAR 0x07u

#define LSR_DR      0x01u
#define LSR_OE      0x02u
#define LSR_PE      0x04u
#define LSR_FE      0x08u
#define LSR_BI      0x10u
#define LSR_THRE    0x20u
#define LSR_TEMT    0x40u

#define UART_FIFO   16u
#define TX_WAIT_MS  20u

static uint16_t divisor = UART_DEFAULT_DIVISOR;
static bool     is_open;
static uart_stats_t stats;

/* Saved controller state, restored on close. */
static uint8_t saved_lcr, saved_ier, saved_mcr, saved_dll, saved_dlm;

void uart_set_divisor(uint16_t d)
{
    divisor = d ? d : 1;
}

uint16_t uart_get_divisor(void)
{
    return divisor;
}

const uart_stats_t *uart_stats(void)
{
    return &stats;
}

bool uart_is_open(void)
{
    return is_open;
}

static void note_lsr(uint8_t lsr)
{
    if (lsr & LSR_OE) stats.overruns++;
    if (lsr & LSR_PE) stats.parity_errors++;
    if (lsr & LSR_FE) stats.framing_errors++;
    if (lsr & LSR_BI) stats.breaks++;
}

static bool wait_lsr(uint8_t mask, uint16_t ms)
{
    clock_t start = clock();

    do {
        uint8_t lsr = U_LSR;
        if (lsr != 0xFF && (lsr & mask) == mask)
            return true;
    } while (TICKS_SINCE(start) < MS_TO_TICKS(ms));

    return false;
}

bool uart_probe(void)
{
    uint8_t old = U_SCR;
    bool ok;

    U_SCR = 0x55;
    ok = (U_SCR == 0x55);
    U_SCR = 0xAA;
    ok = ok && (U_SCR == 0xAA);
    U_SCR = old;

    return ok && U_LSR != 0xFF;
}

bool uart_open_hw(bool loopback)
{
    if (is_open)
        uart_close_hw();

    if (!uart_probe())
        return false;

    saved_lcr = U_LCR;
    saved_mcr = U_MCR;

    U_LCR = saved_lcr & (uint8_t)~LCR_DLAB;
    saved_ier = U_IER;
    U_IER = 0;

    U_LCR = saved_lcr | LCR_DLAB;
    saved_dll = U_RBR_THR;
    saved_dlm = U_IER;

    U_RBR_THR = (uint8_t)(divisor & 0xFF);
    U_IER     = (uint8_t)(divisor >> 8);
    U_LCR     = LCR_8N1;
    U_FCR     = FCR_ENABLE_AND_CLEAR;
    U_MCR     = loopback ? MCR_LOOP : 0;

    /* Drain anything left in the receiver. */
    for (uint8_t i = 0; i < 2 * UART_FIFO && (U_LSR & LSR_DR); i++)
        (void)U_RBR_THR;

    is_open = true;
    return true;
}

void uart_close_hw(void)
{
    if (!is_open)
        return;

    (void)wait_lsr(LSR_TEMT, TX_WAIT_MS);

    U_LCR = saved_lcr | LCR_DLAB;
    U_RBR_THR = saved_dll;
    U_IER = saved_dlm;
    U_LCR = saved_lcr & (uint8_t)~LCR_DLAB;
    U_IER = saved_ier;
    U_MCR = saved_mcr;
    U_LCR = saved_lcr;

    is_open = false;
}

static bool uart_write(const uint8_t *data, size_t len)
{
    if (!is_open)
        return false;

    while (len) {
        /* With the FIFO enabled, THRE means the TX FIFO is empty. */
        if (!wait_lsr(LSR_THRE, TX_WAIT_MS)) {
            stats.tx_timeouts++;
            return false;
        }
        size_t burst = len < UART_FIFO ? len : UART_FIFO;
        for (size_t i = 0; i < burst; i++)
            U_RBR_THR = data[i];
        data += burst;
        len -= burst;
    }
    return true;
}

static int uart_read(void)
{
    if (!is_open)
        return -1;

    uint8_t lsr = U_LSR;
    if (lsr == 0xFF)
        return -1;
    if (lsr & (LSR_OE | LSR_PE | LSR_FE | LSR_BI))
        note_lsr(lsr);
    if (!(lsr & LSR_DR))
        return -1;

    return U_RBR_THR;
}

/* Hold TX low (BREAK) so a sleeping ESP32 sees a wake edge on its RX pin.
 * PROVISIONAL: depends on the ESP32 wake design (docs/protocol.md). */
static void uart_wake(void)
{
    if (!is_open)
        return;
    (void)wait_lsr(LSR_TEMT, TX_WAIT_MS);
    U_LCR = LCR_8N1 | LCR_BREAK;
    delay(50);
    U_LCR = LCR_8N1;
    delay(5);
}

static bool t_open(void)  { return uart_open_hw(false); }
static void t_close(void) { uart_close_hw(); }

const transport_t transport_uart = {
    .name  = "UART",
    .open  = t_open,
    .close = t_close,
    .wake  = uart_wake,
    .write = uart_write,
    .read  = uart_read,
};

bool uart_loopback_test(bool internal, char *out, uint16_t cap)
{
    static const uint8_t pattern[] = {
        0x55, 0xAA, 0x00, 0xFF, 0x41, 0x7E, 0x81, 0xC3,
        0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0
    };
    bool was_open = is_open;
    uint8_t passed = 0;
    uint8_t got = 0;
    const char *fail = NULL;

    if (was_open)
        uart_close_hw();

    /* internal: MCR loopback, never touches the pads.
     * external: real TX/RX pins; needs TX joined to RX through 1 kOhm. */
    if (!uart_open_hw(internal)) {
        snprintf(out, cap, "FAIL: UART not responding");
        return false;
    }

    uint8_t rev0 = U_REV0, rev1 = U_REV1, rev2 = U_REV2;

    for (uint8_t i = 0; i < sizeof pattern; i++) {
        if (!uart_write(&pattern[i], 1)) {
            fail = "TX timeout";
            break;
        }
        if (!wait_lsr(LSR_DR, 20)) {
            fail = passed ? "RX stopped" : "nothing on RX";
            break;
        }
        uint8_t lsr = U_LSR;
        got = U_RBR_THR;
        if (lsr & (LSR_OE | LSR_PE | LSR_FE | LSR_BI)) {
            fail = "line error";
            break;
        }
        if (got != pattern[i]) {
            fail = "data mismatch";
            break;
        }
        passed++;
    }

    uart_close_hw();

    if (fail && !strcmp(fail, "data mismatch"))
        snprintf(out, cap, "FAIL: sent %02X got %02X (%u/16) rev %02X %02X %02X",
                 pattern[passed], got, passed, rev0, rev1, rev2);
    else if (fail)
        snprintf(out, cap, "FAIL: %s (%u/16) rev %02X %02X %02X",
                 fail, passed, rev0, rev1, rev2);
    else
        snprintf(out, cap, "PASS 16/16, rev %02X %02X %02X",
                 rev0, rev1, rev2);

    if (was_open)
        uart_open_hw(false);

    return fail == NULL;
}

bool uart_toggle_tx(uint8_t cycles, uint16_t half_ms)
{
    bool was_open = is_open;

    if (was_open)
        uart_close_hw();
    if (!uart_open_hw(false))
        return false;

    /* BREAK forces TX low; clearing it returns TX to idle (high). */
    for (uint8_t i = 0; i < cycles; i++) {
        U_LCR = LCR_8N1 | LCR_BREAK;
        delay(half_ms);
        U_LCR = LCR_8N1;
        delay(half_ms);
    }

    uart_close_hw();
    if (was_open)
        uart_open_hw(false);
    return true;
}
