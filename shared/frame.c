#include <string.h>
#include "frame.h"

void frame_parser_reset(frame_parser_t *p)
{
    p->pos = 0;
}

/* Drop bytes up to the next SOF after index 0. */
static void resync(frame_parser_t *p)
{
    uint16_t i;

    for (i = 1; i < p->pos; i++)
        if (p->buf[i] == CC_SOF)
            break;

    if (i >= p->pos) {
        p->pos = 0;
        return;
    }

    memmove(p->buf, p->buf + i, p->pos - i);
    p->pos -= i;
}

bool frame_parser_feed(frame_parser_t *p, uint8_t byte)
{
    if (p->pos == 0 && byte != CC_SOF)
        return false;

    if (p->pos >= CC_MAX_FRAME) {
        /* Cannot happen with the length check below; be defensive. */
        p->pos = 0;
        return false;
    }

    p->buf[p->pos++] = byte;

    for (;;) {
        if (p->pos < 2)
            return false;

        if (p->buf[1] != CC_PROTO_VERSION) {
            resync(p);
            continue;
        }

        if (p->pos < CC_HEADER_LEN)
            return false;

        uint16_t len = FRAME_LEN(p);
        if (len > CC_MAX_PAYLOAD) {
            resync(p);
            continue;
        }

        uint16_t total = CC_HEADER_LEN + len + CC_CRC_LEN;
        if (p->pos < total)
            return false;

        uint16_t crc  = cc_crc16(&p->buf[1], CC_HEADER_LEN - 1 + len);
        uint16_t got  = (uint16_t)(p->buf[total - 2] |
                                   ((uint16_t)p->buf[total - 1] << 8));
        if (crc == got)
            return true;

        p->crc_errors++;
        resync(p);
    }
}

uint16_t frame_encode(uint8_t *out, uint8_t type, uint8_t seq,
                      const uint8_t *payload, uint16_t len)
{
    if (len > CC_MAX_PAYLOAD)
        return 0;

    out[0] = CC_SOF;
    out[1] = CC_PROTO_VERSION;
    out[2] = type;
    out[3] = seq;
    out[4] = (uint8_t)(len & 0xFF);
    out[5] = (uint8_t)(len >> 8);
    if (len)
        memcpy(&out[CC_HEADER_LEN], payload, len);

    uint16_t crc = cc_crc16(&out[1], CC_HEADER_LEN - 1 + len);
    out[CC_HEADER_LEN + len]     = (uint8_t)(crc & 0xFF);
    out[CC_HEADER_LEN + len + 1] = (uint8_t)(crc >> 8);

    return CC_HEADER_LEN + len + CC_CRC_LEN;
}
