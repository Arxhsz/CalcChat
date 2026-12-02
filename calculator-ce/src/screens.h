#ifndef CC_SCREENS_H
#define CC_SCREENS_H

#include <stdbool.h>
#include <stdint.h>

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
void scr_update(void);
void scr_bridge(void);
bool scr_factory_reset(void);  /* true = everything erased; app should exit */

/* Set when the app should close (e.g. after a factory reset). */
extern bool g_quit;

#endif
