#ifndef CC_APP_H
#define CC_APP_H

#include <stdbool.h>
#include <stdint.h>
#include "config.h"
#include "link.h"

extern app_config_t g_cfg;
extern int8_t       g_rssi;   /* last known RSSI, from NET_STATUS */

void app_load_config(void);
void app_save_config(void);
void app_reset_config(void);   /* defaults; nothing is saved on exit */

/* Open the configured transport and handshake. */
link_status_t app_connect(void);

/* Make sure the link is up before an operation; reconnects if needed. */
bool app_ensure_link(void);

/* Background work: heartbeat PING, link-loss detection. */
void app_tick(void);

/* Status line text for the current link. */
const char *app_link_summary(void);
const char *app_wifi_state_text(uint8_t state);

#endif
