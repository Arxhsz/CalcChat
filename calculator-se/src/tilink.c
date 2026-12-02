#include "os.h"
#include "tilink.h"

__sfr __at 0x00 link_port;

#define TIP  0x01
#define RING 0x02

/* Each handshake step gives up after about 30 ms. */
#define STEP_TRIES 2000u

static bool wait_level(uint8_t line, uint8_t want)
{
    for (uint16_t i = 0; i < STEP_TRIES; i++)
        if ((link_port & line) == want)
            return true;
    return false;
}

void tl_release(void)
{
    link_port = 0;
}

bool tl_send(uint8_t b)
{
    /* Lines must be idle (both high) before a byte. */
    if (!wait_level(TIP | RING, TIP | RING))
        return false;
    for (uint8_t i = 0; i < 8; i++, b >>= 1) {
        uint8_t mine = (b & 1) ? RING : TIP;
        uint8_t ack  = (b & 1) ? TIP : RING;
        link_port = mine;                       /* pull our line low      */
        if (!wait_level(ack, 0)) goto fail;     /* receiver acknowledges  */
        link_port = 0;                          /* release ours           */
        if (!wait_level(ack, ack)) goto fail;   /* receiver releases      */
    }
    return true;
fail:
    link_port = 0;
    return false;
}

int tl_recv(uint16_t wait_ms)
{
    uint8_t b = 0;

    /* Wait for the first bit to start (either line pulled low). */
    for (;;) {
        uint8_t l = 0;
        for (uint8_t t = 0; t < 230 && (l = link_port & (TIP | RING)) == (TIP | RING); t++)
            ;
        if (l != (TIP | RING))
            break;
        if (!wait_ms--)
            return -1;
    }

    for (uint8_t i = 0; i < 8; i++) {
        uint8_t l;
        if (i) {
            /* Next bit: wait for a line to go low. */
            uint16_t n = STEP_TRIES;
            while ((l = link_port & (TIP | RING)) == (TIP | RING))
                if (!--n) goto fail;
        } else {
            l = link_port & (TIP | RING);
        }
        bool one = !(l & RING);                 /* RING low = 1, TIP low = 0 */
        uint8_t theirs = one ? RING : TIP;
        uint8_t ack = one ? TIP : RING;
        link_port = ack;                        /* acknowledge             */
        if (!wait_level(theirs, theirs)) goto fail;   /* they release      */
        link_port = 0;                          /* release ack             */
        b >>= 1;
        if (one)
            b |= 0x80;
    }
    return b;
fail:
    link_port = 0;
    return -1;
}

void tl_wake(void)
{
    link_port = TIP;
    delay_ms(50);
    link_port = 0;
    delay_ms(5);
}
