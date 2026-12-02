#ifndef SE_SCREENS_H
#define SE_SCREENS_H
#include <stdbool.h>
#include <stdint.h>

extern bool g_quit;

bool scr_startup(void);
void scr_menu(void);
void scr_chat(uint16_t chat_id, const char *title);
void scr_history(void);
void scr_networks(void);
void scr_settings(void);
void scr_info(void);
bool scr_setup(bool first_run);
bool scr_needs_setup(void);
void scr_update(bool now);
bool scr_factory_reset(void);
#endif
