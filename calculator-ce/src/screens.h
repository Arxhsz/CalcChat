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

#endif
