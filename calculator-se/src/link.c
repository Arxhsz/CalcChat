#include <string.h>
#include <frame.h>
#include <payload.h>
#include "config.h"
#include "link.h"
#include "tilink.h"

link_info_t g_link;

#define RX ((frame_parser_t *)FRAME_RAM)

static uint8_t seq;
static char errtext[32];

static bool put(uint8_t b, uint16_t *crc)
{
    if (crc)
        *crc = cc_crc16_update(*crc, b);
    return tl_send(b);
}

/* Stream a frame out with the CRC computed on the fly: no TX buffer. */
static bool send_frame(uint8_t type, const uint8_t *pl, uint16_t len)
{
    uint16_t crc = 0xFFFF;
    if (!put(CC_SOF, 0) || !put(CC_PROTO_VERSION, &crc) || !put(type, &crc) ||
        !put(seq, &crc) || !put((uint8_t)len, &crc) || !put((uint8_t)(len >> 8), &crc))
        return false;
    for (uint16_t i = 0; i < len; i++)
        if (!put(pl[i], &crc))
            return false;
    return put((uint8_t)crc, 0) && put((uint8_t)(crc >> 8), 0);
}

link_status_t link_request(uint8_t type, const uint8_t *pl, uint16_t len, link_reply_t *r)
{
    ++seq;
    for (uint8_t attempt = 0; attempt < CC_RETRIES; attempt++) {
        frame_parser_reset(RX);
        if (!send_frame(type, pl, len)) {
            tl_release();
            continue;
        }
        /* First byte within ~400 ms, then bytes follow closely. */
        int b = tl_recv(CC_REPLY_TIMEOUT_MS);
        while (b >= 0) {
            if (frame_parser_feed(RX, (uint8_t)b)) {
                if (FRAME_SEQ(RX) != seq) {
                    frame_parser_reset(RX);
                } else {
                    g_link.idle_ticks = 0;
                    r->type = FRAME_TYPE(RX);
                    r->len = FRAME_LEN(RX);
                    r->data = FRAME_PAYLOAD(RX);
                    r->err_code = 0;
                    if (r->type == CC_ERROR) {
                        r->err_code = r->len ? r->data[0] : 0;
                        return LINK_REMOTE_ERROR;
                    }
                    return r->type == CC_RESPONSE(type) ? LINK_OK : LINK_BAD_REPLY;
                }
            }
            b = tl_recv(60);
        }
    }
    return LINK_TIMEOUT;
}

static link_status_t hello_once(void)
{
    uint8_t buf[16];
    pw_t w;
    link_reply_t r;

    pw_init(&w, buf, sizeof buf);
    pw_u8(&w, CC_PROTO_VERSION);
    pw_u8(&w, CC_MODEL_SE);
    pw_str(&w, APP_VERSION);
    tl_wake();
    link_status_t st = link_request(CC_HELLO, buf, w.len, &r);
    if (st != LINK_OK)
        return st;

    pr_t p;
    pr_init(&p, r.data, r.len);
    uint8_t proto = pr_u8(&p);
    g_link.fw[0] = pr_u8(&p);
    g_link.fw[1] = pr_u8(&p);
    g_link.fw[2] = pr_u8(&p);
    (void)pr_u16(&p);
    g_link.wifi = pr_u8(&p);
    if (p.err || proto != CC_PROTO_VERSION)
        return LINK_BAD_REPLY;
    g_link.flags = p.pos < p.len ? pr_u8(&p) : 0;
    return LINK_OK;
}

link_status_t link_hello(void)
{
    link_status_t st = LINK_TIMEOUT;
    for (uint8_t i = 0; i < 2 && st == LINK_TIMEOUT; i++)
        st = hello_once();
    g_link.up = st == LINK_OK;
    return st;
}

void link_tick(void)
{
    link_reply_t r;
    if (!g_link.up || ++g_link.idle_ticks < 40)      /* ~2 s */
        return;
    if (link_request(CC_PING, 0, 0, &r) == LINK_OK && r.len >= 1) {
        g_link.wifi = r.data[0];
        g_link.flags = r.len >= 3 ? r.data[2] : 0;
    } else {
        g_link.up = false;
    }
}

const char *link_error_text(link_status_t st, const link_reply_t *r)
{
    switch (st) {
    case LINK_OK:      return "OK";
    case LINK_TIMEOUT: return "ESP32 not responding";
    case LINK_BAD_REPLY: return "Unexpected reply";
    default: break;
    }
    uint16_t n = r && r->len > 1 ? r->len - 1 : 0;
    if (n >= sizeof errtext)
        n = sizeof errtext - 1;
    memcpy(errtext, r->data + 1, n);
    errtext[n] = '\0';
    return n ? errtext : "ESP32 error";
}
