#include <string.h>
#include "link.h"
#include "os.h"
#include "ui.h"
#include "wrap.h"

char *u8s(char *out, uint16_t v)
{
    char tmp[6];
    uint8_t n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        *out++ = tmp[--n];
    *out = '\0';
    return out;
}

char *cat(char *out, const char *s)
{
    while ((*out = *s++))
        out++;
    return out;
}

void ui_header(const char *title)
{
    lcd_clear();
    lcd_fill(0, 0, LCD_W, 7, true);
    lcd_text(2, 1, title);
    /* Link + Wi-Fi status on the right, then invert so it reads white. */
    const char *st = !g_link.up ? "x" :
                     g_link.wifi == CC_WIFI_CONNECTED ? "W" : "-";
    lcd_fill(LCD_W - 14, 0, 14, 7, false);
    if (g_link.flags & CC_FLAG_UPDATE)
        lcd_text(LCD_W - 13, 1, "*");
    lcd_text(LCD_W - 5, 1, st);
    lcd_invert(0, 0, LCD_W, 7);
}

void ui_softkeys(const char *f1, const char *f2, const char *f3, const char *f4, const char *f5)
{
    const char *k[5] = { f1, f2, f3, f4, f5 };
    lcd_fill(0, FOOT_Y, LCD_W, LCD_H - FOOT_Y, false);   /* no leftovers */
    lcd_hline(0, FOOT_Y - 1, LCD_W);
    for (uint8_t i = 0; i < 5; i++) {
        uint8_t slot = (uint8_t)(i * 19 + (i > 2));
        if (i)
            lcd_fill(slot - 1, FOOT_Y + 1, 1, 5, true);
        if (k[i] && k[i][0]) {
            uint8_t n = (uint8_t)strlen(k[i]);
            if (n > 4) n = 4;
            lcd_textn(slot + (19 - n * CH_W) / 2 + 1, FOOT_Y + 1, k[i], n);
        }
    }
}

static void idle(void)
{
    link_tick();
}

uint8_t ui_key(void)
{
    return wait_key(idle);
}

uint8_t ui_poll(void)
{
    return os_getcsc();
}

uint8_t ui_wrap(uint8_t y, uint8_t rows, const char *s)
{
    uint16_t n = (uint16_t)strlen(s), adv;
    uint8_t used = 0;
    while (n && used < rows) {
        uint16_t len = wrap_next(s, n, COLS, &adv);
        lcd_textn(0, y + used * CH_H, s, (uint8_t)len);
        s += adv;
        n -= adv;
        used++;
    }
    return used;
}

void dialog(const char *title, const char *body, const char *k1, const char *k5)
{
    lcd_fill(2, 10, LCD_W - 4, 44, false);
    lcd_rect(2, 10, LCD_W - 4, 44);
    lcd_fill(2, 10, LCD_W - 4, 7, true);
    lcd_fill(3, 11, LCD_W - 6, 5, false);
    lcd_text(5, 11, title);
    lcd_invert(3, 11, LCD_W - 6, 5);
    /* Body wrapped to 22 columns inside the box. */
    uint16_t n = (uint16_t)strlen(body), adv;
    for (uint8_t row = 0; n && row < 5; row++) {
        uint16_t len = wrap_next(body, n, 22, &adv);
        lcd_textn(5, 19 + row * CH_H, body, (uint8_t)len);
        body += adv;
        n -= adv;
    }
    ui_softkeys(k1, "", "", "", k5);
    lcd_show();
}

void ui_message(const char *title, const char *body)
{
    dialog(title, body, "", "OK");
    for (;;) {
        uint8_t k = ui_key();
        if (k == K_ENTER || k == K_GRAPH || k == K_CLEAR || k == K_YEQU)
            return;
    }
}

bool ui_confirm(const char *title, const char *body)
{
    dialog(title, body, "No", "Yes");
    for (;;) {
        uint8_t k = ui_key();
        if (k == K_ENTER || k == K_GRAPH)
            return true;
        if (k == K_CLEAR || k == K_YEQU)
            return false;
    }
}

void ui_busy(const char *msg)
{
    lcd_fill(6, 24, LCD_W - 12, 13, false);
    lcd_rect(6, 24, LCD_W - 12, 13);
    lcd_center(28, msg);
    lcd_show();
}

int ui_menu(const char *title, const char *const *labels, uint8_t count, uint8_t sel)
{
    uint8_t top = 0;
    for (;;) {
        if (sel < top) top = sel;
        if (sel >= top + BODY_ROWS) top = sel - BODY_ROWS + 1;
        ui_header(title);
        for (uint8_t r = 0; r < BODY_ROWS && top + r < count; r++)
            lcd_text(2, BODY_Y + r * CH_H, labels[top + r]);
        lcd_invert(0, BODY_Y + (sel - top) * CH_H - 1, LCD_W, CH_H);
        ui_softkeys("Back", "", "", "", "Open");
        lcd_show();
        uint8_t k = ui_key();
        if (k == K_UP) sel = sel ? sel - 1 : count - 1;
        else if (k == K_DOWN) sel = (uint8_t)((sel + 1) % count);
        else if (k == K_ENTER || k == K_GRAPH) return sel;
        else if (k == K_CLEAR || k == K_YEQU) return -1;
    }
}

/* ---- text entry ----------------------------------------------------- */

enum { MODE_LOWER, MODE_UPPER, MODE_NUM };

/* Green ALPHA letters: a..z in key order (same layout as the CE app). */
static const uint8_t letter_keys[26] = {
    K_MATH, K_APPS, K_PRGM, K_RECIP, K_SIN, K_COS, K_TAN, K_POWER, K_SQUARE,
    K_COMMA, K_LPAREN, K_RPAREN, K_DIV, K_LOG, K_7, K_8, K_9, K_MUL, K_LN,
    K_4, K_5, K_6, K_SUB, K_STORE, K_1, K_2
};

static char key_char(uint8_t k, uint8_t mode)
{
    if (mode != MODE_NUM) {
        for (uint8_t i = 0; i < 26; i++)
            if (letter_keys[i] == k)
                return (char)((mode == MODE_UPPER ? 'A' : 'a') + i);
        switch (k) {
        case K_3: return '\'';
        case K_ADD: return '"';
        case K_0: case K_XTON: return ' ';
        case K_DECPNT: return ':';
        case K_CHS: return '?';
        case K_VARS: return '.';
        case K_STAT: return ',';
        default: return 0;
        }
    }
    switch (k) {
    case K_0: return '0'; case K_1: return '1'; case K_2: return '2';
    case K_3: return '3'; case K_4: return '4'; case K_5: return '5';
    case K_6: return '6'; case K_7: return '7'; case K_8: return '8';
    case K_9: return '9'; case K_ADD: return '+'; case K_SUB: return '-';
    case K_MUL: return '*'; case K_DIV: return '/'; case K_POWER: return '^';
    case K_LPAREN: return '('; case K_RPAREN: return ')';
    case K_DECPNT: return '.'; case K_COMMA: return ',';
    case K_CHS: return '-'; case K_STORE: return '=';
    case K_XTON: return 'x'; case K_SQUARE: return '2';
    case K_MATH: return '!'; case K_APPS: return '<'; case K_PRGM: return '>';
    case K_RECIP: return '%';
    default: return 0;
    }
}

bool ui_input(const char *title, const char *label, char *buf, uint8_t cap, bool masked)
{
    static const char *const modes[] = { "abc", "ABC", "123" };
    uint8_t mode = MODE_LOWER;
    uint8_t len = (uint8_t)strlen(buf);

    for (;;) {
        ui_header(title);
        lcd_text(0, BODY_Y, label);
        /* Show the end of the text in up to 6 rows of 24. */
        char shown[24 * 6 + 2];
        uint8_t start = len > 24 * 6 - 1 ? len - (24 * 6 - 1) : 0;
        uint8_t n = 0;
        for (uint8_t i = start; i < len; i++)
            shown[n++] = masked ? '*' : buf[i];
        shown[n++] = '_';
        shown[n] = '\0';
        for (uint8_t row = 0; row * 24 < n; row++)
            lcd_textn(0, BODY_Y + 8 + row * CH_H, shown + row * 24, 24);
        ui_softkeys("Back", "", modes[mode], "Del", "OK");
        lcd_show();

        uint8_t k = ui_key();
        if (k == K_YEQU || (k == K_CLEAR && !len))
            return false;
        if (k == K_CLEAR) {
            len = 0;
        } else if (k == K_ENTER || k == K_GRAPH) {
            buf[len] = '\0';
            return true;
        } else if (k == K_ALPHA || k == K_ZOOM) {
            mode = (uint8_t)((mode + 1) % 3);
        } else if (k == K_DEL || k == K_TRACE || k == K_LEFT) {
            if (len) len--;
        } else {
            char c = key_char(k, mode);
            if (c && len + 1 < cap)
                buf[len++] = c;
        }
        buf[len] = '\0';
    }
}
