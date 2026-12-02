#include <stdio.h>
#include <string.h>
#include <sys/timers.h>
#include "frame.h"
#include "link.h"
#include "payload.h"
#include "transport.h"

link_info_t  g_link;
link_stats_t g_link_stats;

static const transport_t *tp;
static uint8_t  mode;
static uint8_t  seq;
static uint8_t  txbuf[CC_MAX_FRAME];
static frame_parser_t rx;
static char     errtext[48];

bool link_open(uint8_t m)
{
    link_close();

    mode = m;
    tp = (m == LINK_MODE_DEMO) ? &transport_demo : &transport_uart;
    memset(&g_link, 0, sizeof g_link);

    if (!tp->open())
        return false;

    g_link.open = true;
    return true;
}

#ifdef CC_HOST_TEST
/* Host tests only: run the link over an arbitrary transport. */
void link_test_set_transport(const transport_t *t)
{
    link_close();
    tp = t;
    memset(&g_link, 0, sizeof g_link);
    g_link.open = tp->open();
}
#endif

void link_close(void)
{
    if (tp && g_link.open)
        tp->close();
    g_link.open = false;
    g_link.up = false;
}

uint8_t link_mode(void)
{
    return mode;
}

const char *link_transport_name(void)
{
    return tp ? tp->name : "none";
}

static void drain_rx(void)
{
    /* Bounded: never spin forever on a stuck line. */
    for (uint16_t i = 0; i < CC_MAX_FRAME && tp->read() >= 0; i++)
        ;
}

link_status_t link_request(uint8_t type, const uint8_t *payload,
                           uint16_t len, link_reply_t *reply)
{
    if (!g_link.open)
        return LINK_NOT_OPEN;

    uint16_t flen = frame_encode(txbuf, type, ++seq, payload, len);
    if (!flen)
        return LINK_TX_FAILED;

    g_link_stats.requests++;
    g_link.last_tx = clock();

    for (uint8_t attempt = 0; attempt < CC_RETRIES; attempt++) {
        if (attempt)
            g_link_stats.retries++;

        drain_rx();
        frame_parser_reset(&rx);

        if (!tp->write(txbuf, flen))
            continue;

        clock_t start = clock();
        while (TICKS_SINCE(start) < MS_TO_TICKS(CC_REPLY_TIMEOUT_MS)) {
            int b = tp->read();
            if (b < 0)
                continue;
            if (!frame_parser_feed(&rx, (uint8_t)b))
                continue;

            if (FRAME_SEQ(&rx) != seq) {
                /* Stale reply to an earlier attempt; keep listening. */
                frame_parser_reset(&rx);
                continue;
            }

            g_link_stats.replies++;
            g_link_stats.crc_errors = rx.crc_errors;
            g_link.last_ok = clock();

            reply->type = FRAME_TYPE(&rx);
            reply->len  = FRAME_LEN(&rx);
            reply->data = FRAME_PAYLOAD(&rx);
            reply->err_code = 0;

            if (reply->type == CC_ERROR) {
                g_link_stats.remote_errors++;
                reply->err_code = reply->len ? reply->data[0] : 0;
                return LINK_REMOTE_ERROR;
            }
            if (reply->type != CC_RESPONSE(type))
                return LINK_BAD_REPLY;
            return LINK_OK;
        }
    }

    g_link_stats.timeouts++;
    g_link_stats.crc_errors = rx.crc_errors;
    return LINK_TIMEOUT;
}

/* One wake + HELLO (with the usual 3 x 400 ms retries). */
link_status_t link_hello_attempt(void)
{
    uint8_t buf[24];
    pw_t w;
    link_reply_t reply;

    if (!g_link.open)
        return LINK_NOT_OPEN;

    pw_init(&w, buf, sizeof buf);
    pw_u8(&w, CC_PROTO_VERSION);
    pw_u8(&w, CC_MODEL_CE);
    pw_str(&w, APP_VERSION);

    tp->wake();
    link_status_t st = link_request(CC_HELLO, buf, w.len, &reply);
    if (st != LINK_OK) {
        g_link.up = false;
        return st;
    }

    pr_t r;
    pr_init(&r, reply.data, reply.len);
    uint8_t proto = pr_u8(&r);
    g_link.fw[0] = pr_u8(&r);
    g_link.fw[1] = pr_u8(&r);
    g_link.fw[2] = pr_u8(&r);
    g_link.caps = pr_u16(&r);
    g_link.wifi_state = pr_u8(&r);
    if (r.err || proto != CC_PROTO_VERSION) {
        g_link.up = false;
        return LINK_BAD_REPLY;
    }
    /* Optional trailing flags byte (firmware 0.2.1+). */
    g_link.flags = r.pos < r.len ? pr_u8(&r) : 0;

    if (r.err) {
        g_link.up = false;
        return LINK_BAD_REPLY;
    }

    g_link.up = true;
    return LINK_OK;
}

link_status_t link_hello(void)
{
    /* ~2 x 1.2 s of attempts: covers ESP32 deep-sleep wake and boot. */
    link_status_t st = LINK_NOT_OPEN;
    for (uint8_t round = 0; round < LINK_HELLO_ROUNDS; round++) {
        st = link_hello_attempt();
        if (st != LINK_TIMEOUT)
            break;
    }
    return st;
}

const char *link_error_text(link_status_t st, const link_reply_t *reply)
{
    switch (st) {
    case LINK_OK:
        return "OK";
    case LINK_TIMEOUT:
        return "ESP32 not responding";
    case LINK_BAD_REPLY:
        return "Unexpected reply";
    case LINK_NOT_OPEN:
        return "Link not open";
    case LINK_TX_FAILED:
        return "Send failed";
    case LINK_REMOTE_ERROR:
        break;
    }

    /* ERROR payload: u8 code, text message. */
    uint16_t n = reply && reply->len > 1 ? reply->len - 1 : 0;
    if (n >= sizeof errtext)
        n = sizeof errtext - 1;
    if (n) {
        memcpy(errtext, reply->data + 1, n);
        errtext[n] = '\0';
    } else {
        snprintf(errtext, sizeof errtext, "ESP32 error %u",
                 reply ? reply->err_code : 0);
    }
    return errtext;
}
