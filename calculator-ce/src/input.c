#include <string.h>
#include <ti/getcsc.h>
#include <graphx.h>
#include "input.h"
#include "ui.h"

void tf_init(textfield_t *tf, char *buf, uint16_t cap)
{
    tf->buf = buf;
    tf->cap = cap;
    tf->mode = INPUT_LOWER;
    tf->masked = false;
    tf_clear(tf);
}

void tf_clear(textfield_t *tf)
{
    tf->len = 0;
    tf->cursor = 0;
    tf->buf[0] = '\0';
}

void tf_set(textfield_t *tf, const char *s)
{
    size_t n = strlen(s);
    if (n >= tf->cap)
        n = tf->cap - 1;
    memcpy(tf->buf, s, n);
    tf->buf[n] = '\0';
    tf->len = (uint16_t)n;
    tf->cursor = (uint16_t)n;
}

const char *tf_mode_label(const textfield_t *tf)
{
    static const char *const labels[] = { "abc", "ABC", "123" };
    return labels[tf->mode];
}

static char letter_for(uint8_t key)
{
    switch (key) {
    case sk_Math:   return 'a';
    case sk_Apps:   return 'b';
    case sk_Prgm:   return 'c';
    case sk_Recip:  return 'd';
    case sk_Sin:    return 'e';
    case sk_Cos:    return 'f';
    case sk_Tan:    return 'g';
    case sk_Power:  return 'h';
    case sk_Square: return 'i';
    case sk_Comma:  return 'j';
    case sk_LParen: return 'k';
    case sk_RParen: return 'l';
    case sk_Div:    return 'm';
    case sk_Log:    return 'n';
    case sk_7:      return 'o';
    case sk_8:      return 'p';
    case sk_9:      return 'q';
    case sk_Mul:    return 'r';
    case sk_Ln:     return 's';
    case sk_4:      return 't';
    case sk_5:      return 'u';
    case sk_6:      return 'v';
    case sk_Sub:    return 'w';
    case sk_Store:  return 'x';
    case sk_1:      return 'y';
    case sk_2:      return 'z';
    default:        return 0;
    }
}

/* Keys that type the same thing in both letter modes. */
static char letter_punct_for(uint8_t key)
{
    switch (key) {
    case sk_3:      return '\'';   /* theta position */
    case sk_Add:    return '"';
    case sk_0:      return ' ';
    case sk_DecPnt: return ':';
    case sk_Chs:    return '?';
    case sk_Vars:   return '.';
    case sk_Stat:   return ',';
    default:        return 0;
    }
}

static char number_for(uint8_t key)
{
    switch (key) {
    case sk_0: return '0';
    case sk_1: return '1';
    case sk_2: return '2';
    case sk_3: return '3';
    case sk_4: return '4';
    case sk_5: return '5';
    case sk_6: return '6';
    case sk_7: return '7';
    case sk_8: return '8';
    case sk_9: return '9';
    case sk_DecPnt: return '.';
    case sk_Chs:    return '-';
    case sk_Add:    return '+';
    case sk_Sub:    return '-';
    case sk_Mul:    return '*';
    case sk_Div:    return '/';
    case sk_Power:  return '^';
    case sk_LParen: return '(';
    case sk_RParen: return ')';
    case sk_Comma:  return ',';
    case sk_Math:   return '=';
    case sk_Apps:   return '<';
    case sk_Prgm:   return '>';
    case sk_Recip:  return '!';
    case sk_Sin:    return '?';
    case sk_Cos:    return '\'';
    case sk_Tan:    return '"';
    case sk_Square: return '%';
    case sk_Log:    return '#';
    case sk_Ln:     return '&';
    case sk_Store:  return '@';
    case sk_Vars:   return '_';
    case sk_Stat:   return ';';
    default:        return 0;
    }
}

static bool insert_char(textfield_t *tf, char c)
{
    if (tf->len + 1 >= tf->cap)
        return false;
    memmove(tf->buf + tf->cursor + 1, tf->buf + tf->cursor,
            tf->len - tf->cursor + 1);
    tf->buf[tf->cursor++] = c;
    tf->len++;
    return true;
}

uint8_t tf_key(textfield_t *tf, uint8_t key)
{
    char c = 0;

    switch (key) {
    case sk_Alpha:
        tf->mode = (uint8_t)((tf->mode + 1) % 3);
        return INPUT_CHANGED;
    case sk_Enter:
        return INPUT_SUBMIT;
    case sk_Clear:
        if (tf->len == 0)
            return INPUT_CANCEL;
        tf_clear(tf);
        return INPUT_CHANGED;
    case sk_Left:
        if (tf->cursor)
            tf->cursor--;
        return INPUT_CHANGED;
    case sk_Right:
        if (tf->cursor < tf->len)
            tf->cursor++;
        return INPUT_CHANGED;
    case sk_Del:
        if (tf->cursor == 0)
            return INPUT_NONE;
        memmove(tf->buf + tf->cursor - 1, tf->buf + tf->cursor,
                tf->len - tf->cursor + 1);
        tf->cursor--;
        tf->len--;
        return INPUT_CHANGED;
    case sk_GraphVar:
        c = ' ';
        break;
    default:
        if (tf->mode == INPUT_NUM) {
            c = number_for(key);
        } else {
            c = letter_for(key);
            if (c && tf->mode == INPUT_UPPER)
                c = (char)(c - 'a' + 'A');
            if (!c)
                c = letter_punct_for(key);
        }
        break;
    }

    if (!c)
        return INPUT_UNHANDLED;
    return insert_char(tf, c) ? INPUT_CHANGED : INPUT_NONE;
}

void tf_draw(const textfield_t *tf, int x, int y, uint8_t cols,
             uint8_t rows, bool focused)
{
    /* Wrap at fixed width so cursor maths stays simple. */
    uint16_t cursor_line = tf->cursor / cols;
    uint16_t total_lines = tf->len / cols + 1;
    uint16_t first = 0;

    if (cursor_line >= rows)
        first = cursor_line - rows + 1;
    if (first + rows > total_lines && total_lines > rows)
        first = total_lines - rows;

    int w = cols * UI_CHAR_W + 8;
    int h = rows * UI_LINE_H + 6;

    gfx_SetColor(C_INPUT);
    gfx_FillRectangle(x, y, w, h);
    gfx_SetColor(focused ? C_ACCENT : C_BORDER);
    gfx_Rectangle(x, y, w, h);

    for (uint8_t row = 0; row < rows; row++) {
        uint16_t start = (first + row) * cols;
        if (start > tf->len)
            break;
        uint16_t n = tf->len - start;
        if (n > cols)
            n = cols;
        int ty = y + 4 + row * UI_LINE_H;
        if (tf->masked) {
            for (uint16_t i = 0; i < n; i++)
                ui_text(x + 4 + i * UI_CHAR_W, ty, "*", C_TEXT);
        } else {
            ui_text_n(x + 4, ty, tf->buf + start, n, C_TEXT);
        }
    }

    if (focused) {
        uint16_t cl = cursor_line - first;
        if (cl < rows) {
            int cx = x + 4 + (tf->cursor % cols) * UI_CHAR_W;
            int cy = y + 3 + cl * UI_LINE_H;
            gfx_SetColor(C_ACCENT);
            gfx_FillRectangle(cx, cy, 2, UI_LINE_H);
        }
    }

    if (tf->len == 0 && !tf->masked)
        ui_text(x + 8, y + 4, "Type here...", C_MUTED);
}
