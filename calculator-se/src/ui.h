/* Screen furniture shared by all SE screens (same layout ideas as the CE). */
#ifndef SE_UI_H
#define SE_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "lcd.h"

#define BODY_Y   8
#define FOOT_Y   57
#define BODY_ROWS 8

void ui_header(const char *title);
void ui_softkeys(const char *f1, const char *f2, const char *f3, const char *f4, const char *f5);
uint8_t ui_key(void);                      /* wait, with heartbeat */
uint8_t ui_poll(void);                     /* no wait */
void ui_message(const char *title, const char *body);
bool ui_confirm(const char *title, const char *body);
void dialog(const char *title, const char *body, const char *k1, const char *k5);
void ui_busy(const char *msg);
/* Word-wrapped text in rows of 24 columns; returns rows used. */
uint8_t ui_wrap(uint8_t y, uint8_t rows, const char *s);
/* Simple list: labels[i] for i < count; returns selection or -1 (back). */
int ui_menu(const char *title, const char *const *labels, uint8_t count, uint8_t sel);
/* Text entry on its own screen. Returns false if cancelled. */
bool ui_input(const char *title, const char *label, char *buf, uint8_t cap, bool masked);

/* Small helpers (no printf on the SE). */
char *u8s(char *out, uint16_t v);          /* decimal, returns end */
char *cat(char *out, const char *s);       /* append, returns end */

#endif
