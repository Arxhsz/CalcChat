/* Request/response engine (calculator = master), same rules as the CE app:
 * 3 attempts with the same SEQ, the ESP32 replays its cached reply. */
#ifndef SE_LINK_H
#define SE_LINK_H

#include <stdbool.h>
#include <stdint.h>
#include <calcchat_protocol.h>

typedef enum {
    LINK_OK = 0, LINK_TIMEOUT, LINK_REMOTE_ERROR, LINK_BAD_REPLY
} link_status_t;

typedef struct {
    uint8_t        type;
    uint16_t       len;
    const uint8_t *data;     /* valid until the next request */
    uint8_t        err_code;
} link_reply_t;

typedef struct {
    bool    up;
    uint8_t fw[3];
    uint8_t wifi;
    uint8_t flags;           /* CC_FLAG_* */
    uint8_t idle_ticks;      /* heartbeat counter (50 ms units) */
} link_info_t;

extern link_info_t g_link;

link_status_t link_request(uint8_t type, const uint8_t *pl, uint16_t len, link_reply_t *r);
link_status_t link_hello(void);         /* wake + HELLO, two rounds */
void          link_tick(void);          /* PING every ~2 s while idle */
const char   *link_error_text(link_status_t st, const link_reply_t *r);

#endif
