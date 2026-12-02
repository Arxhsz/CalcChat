#ifndef CC_LINK_H
#define CC_LINK_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <calcchat_protocol.h>
#include "config.h"

typedef enum {
    LINK_OK = 0,
    LINK_TIMEOUT,       /* no valid reply after all retries      */
    LINK_REMOTE_ERROR,  /* ESP32 answered with ERROR              */
    LINK_BAD_REPLY,     /* reply type did not match the request   */
    LINK_NOT_OPEN,      /* transport could not be opened          */
    LINK_TX_FAILED      /* transport refused to send              */
} link_status_t;

typedef struct {
    uint8_t        type;
    uint16_t       len;
    const uint8_t *data;     /* valid until the next request */
    uint8_t        err_code; /* set for LINK_REMOTE_ERROR     */
} link_reply_t;

typedef struct {
    bool     open;
    bool     up;             /* handshake done and replies arriving */
    uint8_t  fw[3];
    uint16_t caps;
    uint8_t  wifi_state;
    uint8_t  flags;          /* CC_FLAG_* from HELLO / PING (0 if absent) */
    clock_t  last_ok;        /* time of the last valid reply */
    clock_t  last_tx;        /* time of the last request     */
} link_info_t;

typedef struct {
    uint32_t requests;
    uint32_t replies;
    uint32_t retries;
    uint32_t timeouts;
    uint32_t remote_errors;
    uint32_t crc_errors;
} link_stats_t;

bool          link_open(uint8_t mode);
void          link_close(void);
uint8_t       link_mode(void);
const char   *link_transport_name(void);

/* Wake + HELLO, retried for about 2.5 s (LINK_HELLO_ROUNDS attempts). */
#define LINK_HELLO_ROUNDS 2
link_status_t link_hello(void);
link_status_t link_hello_attempt(void);   /* one round, for progress UIs */

link_status_t link_request(uint8_t type, const uint8_t *payload,
                           uint16_t len, link_reply_t *reply);

/* Human-readable description of the last failure. */
const char   *link_error_text(link_status_t st, const link_reply_t *reply);

extern link_info_t  g_link;
extern link_stats_t g_link_stats;

#endif
