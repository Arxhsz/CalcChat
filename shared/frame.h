#ifndef CC_FRAME_H
#define CC_FRAME_H

#include <stdbool.h>
#include <stdint.h>
#include <calcchat_protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Incremental frame receiver with SOF resynchronisation. */
typedef struct {
    uint8_t  buf[CC_MAX_FRAME];
    uint16_t pos;
    uint16_t crc_errors;
} frame_parser_t;

#define FRAME_TYPE(p)    ((p)->buf[2])
#define FRAME_SEQ(p)     ((p)->buf[3])
#define FRAME_LEN(p)     ((uint16_t)((p)->buf[4] | ((uint16_t)(p)->buf[5] << 8)))
#define FRAME_PAYLOAD(p) (&(p)->buf[CC_HEADER_LEN])

void frame_parser_reset(frame_parser_t *p);

/* Feed one byte. Returns true when buf holds a complete, CRC-valid frame.
 * Call frame_parser_reset() before feeding the next frame. */
bool frame_parser_feed(frame_parser_t *p, uint8_t byte);

/* Encode a frame into out (at least CC_MAX_FRAME bytes). Returns its size,
 * or 0 if len exceeds CC_MAX_PAYLOAD. */
uint16_t frame_encode(uint8_t *out, uint8_t type, uint8_t seq,
                      const uint8_t *payload, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif
