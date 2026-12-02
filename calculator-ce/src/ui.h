#ifndef CC_UI_H
#define CC_UI_H

#include <stdbool.h>
#include <stdint.h>

#define UI_W          320
#define UI_H          240
#define UI_CHAR_W     8
#define UI_LINE_H     10
#define UI_HEADER_H   18
#define UI_FOOTER_H   18
#define UI_FOOTER_Y   (UI_H - UI_FOOTER_H)
#define UI_BODY_Y     (UI_HEADER_H + 2)
#define UI_BODY_H     (UI_FOOTER_Y - UI_BODY_Y)
#define UI_MARGIN     6
#define UI_COLS       ((UI_W - 2 * UI_MARGIN) / UI_CHAR_W)   /* 38 */
#define UI_ROW_H      20

/* Palette indices; values depend on the theme. */
enum ui_color {
    C_BG = 1,
    C_PANEL,
    C_SELECT,
    C_TEXT,
    C_MUTED,
    C_ACCENT,
    C_BUBBLE,
    C_ERROR,
    C_WARN,
    C_BORDER,
    C_ON_ACCENT,
    C_INPUT
};

void ui_init(uint8_t theme);
void ui_set_theme(uint8_t theme);
void ui_end(void);

void ui_begin_frame(void);
void ui_end_frame(void);

/* Header with title plus link and Wi-Fi indicators. */
void ui_header(const char *title);
/* Softkey labels for the five keys under the screen (y=..graph). */
void ui_softkeys(const char *f1, const char *f2, const char *f3,
                 const char *f4, const char *f5);

void ui_text_scale(uint8_t s);   /* use instead of gfx_SetTextScale */
void ui_text(int x, int y, const char *s, uint8_t color);
void ui_text_n(int x, int y, const char *s, uint16_t n, uint8_t color);
void ui_text_center(int y, const char *s, uint8_t color);
void ui_text_right(int right_x, int y, const char *s, uint8_t color);

/* Word-wrapped text; returns lines drawn (or that would be drawn). */
uint16_t ui_wrap(int x, int y, uint8_t cols, uint16_t max_lines,
                 const char *s, uint8_t color);

/* Selectable rows. *top is adjusted to keep sel visible. */
typedef const char *(*ui_label_fn)(uint16_t index, void *ctx,
                                   const char **right);
void ui_list(int y, uint8_t rows, uint16_t count, uint16_t sel,
             uint16_t *top, ui_label_fn label, void *ctx);

void ui_wifi_icon(int x, int y, uint8_t state, int8_t rssi);
/* Calculator battery: level 0 (empty) .. 4 (full), cached for 10 s. */
uint8_t ui_battery_level(bool *charging);
void ui_battery_icon(int x, int y);

/* Poll a key (non-blocking) and run background work (heartbeat). */
uint8_t ui_poll_key(void);
/* Block until a key is pressed. */
uint8_t ui_wait_key(void);

/* Modal dialogs drawn over the current frame. */
void ui_message(const char *title, const char *body);
bool ui_confirm(const char *title, const char *body);
bool ui_confirm_ex(const char *title, const char *body, const char *keys);
enum { UI_NO = 0, UI_YES = 1, UI_THIRD = 2 };
uint8_t ui_ask3(const char *title, const char *body, const char *keys, bool del_key);
/* Shown immediately during a blocking operation. */
void ui_busy(const char *msg);
/* Full-screen text entry. Returns false if cancelled. */
bool ui_prompt_text(const char *title, const char *label, char *buf,
                    uint16_t cap, bool masked);
/* Same, starting in a given typing mode (INPUT_LOWER/UPPER/NUM). */
bool ui_prompt_text_ex(const char *title, const char *label, char *buf,
                       uint16_t cap, bool masked, uint8_t mode);

#endif
