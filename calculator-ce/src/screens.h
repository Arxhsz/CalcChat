#ifndef CC_SCREENS_H
#define CC_SCREENS_H

#include <stdbool.h>
#include <stdint.h>
#include "calcchat_protocol.h"

bool scr_startup(void);        /* false = user chose to exit */
void scr_menu(void);
void scr_chat(uint16_t chat_id, const char *title); /* id 0 = new chat */
void scr_history(void);
void scr_networks(void);
void scr_settings(void);
void scr_info(void);
bool scr_setup(bool first_run);   /* welcome -> Wi-Fi -> name -> PIN */
bool net_setup_wifi(void);
bool pair_register(const char *name, const char *pin, char *msg, uint16_t cap);
bool pair_is_done(void);
bool pair_has_key(void);
typedef struct {
    uint8_t state, flags;            /* CC_PAIR_*, CC_PAIR_FLAG_*        */
    char name[CC_MAX_TITLE + 1];
    char msg[64];
} pair_info_t;
bool pair_info(pair_info_t *p);
/* Register with the gateway (enrollment key, else the setup PIN), asking
 * for another name if it is taken. False if the user gave up or blocked. */
bool setup_register(char *name, uint16_t cap, bool ask_name);
void scr_rejoin(void);
void scr_update(void);
void scr_update_run(bool install_now);
bool fw_ready_version(char *ver, uint8_t cap, char *cur, uint8_t cur_cap);
void scr_bridge(void);
bool scr_factory_reset(void);  /* true = everything erased; app should exit */

/* Set when the app should close (e.g. after a factory reset). */
extern bool g_quit;

#endif
