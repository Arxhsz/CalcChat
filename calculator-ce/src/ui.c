#include <string.h>
#include <graphx.h>
#include <sys/power.h>
#include <sys/timers.h>
#include <ti/getcsc.h>
#include "app.h"
#include "input.h"
#include "ui.h"
#include "wrap.h"

#define RGB(r, g, b) gfx_RGBTo1555(r, g, b)

static const uint16_t theme_dark[] = {
    [C_BG]        = RGB(0x10, 0x14, 0x16),
    [C_PANEL]     = RGB(0x18, 0x20, 0x24),
    [C_SELECT]    = RGB(0x1E, 0x33, 0x2D),
    [C_TEXT]      = RGB(0xF1, 0xF5, 0xF9),
    [C_MUTED]     = RGB(0x8A, 0x9A, 0xA5),
    [C_ACCENT]    = RGB(0x6E, 0xE7, 0xB7),
    [C_BUBBLE]    = RGB(0x1F, 0x2B, 0x31),
    [C_ERROR]     = RGB(0xF8, 0x71, 0x71),
    [C_WARN]      = RGB(0xFB, 0xBF, 0x24),
    [C_BORDER]    = RGB(0x2A, 0x36, 0x3E),
    [C_ON_ACCENT] = RGB(0x0B, 0x12, 0x10),
    [C_INPUT]     = RGB(0x15, 0x1B, 0x1E),
};

static const uint16_t theme_light[] = {
    [C_BG]        = RGB(0xF4, 0xF7, 0xF8),
    [C_PANEL]     = RGB(0xFF, 0xFF, 0xFF),
    [C_SELECT]    = RGB(0xD4, 0xF3, 0xE6),
    [C_TEXT]      = RGB(0x10, 0x14, 0x16),
    [C_MUTED]     = RGB(0x5B, 0x6B, 0x75),
    [C_ACCENT]    = RGB(0x0E, 0x8F, 0x64),
    [C_BUBBLE]    = RGB(0xE3, 0xEC, 0xEF),
    [C_ERROR]     = RGB(0xC6, 0x28, 0x28),
    [C_WARN]      = RGB(0xA8, 0x6B, 0x00),
    [C_BORDER]    = RGB(0xD3, 0xDC, 0xE1),
    [C_ON_ACCENT] = RGB(0xFF, 0xFF, 0xFF),
    [C_INPUT]     = RGB(0xFF, 0xFF, 0xFF),
};

void ui_set_theme(uint8_t theme)
{
    const uint16_t *p = theme == THEME_LIGHT ? theme_light : theme_dark;
    for (uint8_t i = C_BG; i <= C_INPUT; i++)
        gfx_palette[i] = p[i];
}

/* Text is drawn on a fixed UI_CHAR_W grid. Each glyph is centred in its
 * cell using its natural width, so narrow letters (l, i, !) don't leave a
 * gap on one side ("Cal cChat"). */
static uint8_t glyph_w[0x7F - 0x20];
static uint8_t text_scale = 1;

void ui_text_scale(uint8_t s)
{
    gfx_SetTextScale(s, s);
    text_scale = s;
}

void ui_init(uint8_t theme)
{
    gfx_Begin();
    ui_set_theme(theme);
    ui_text_scale(1);
    gfx_SetMonospaceFont(0);
    for (uint8_t c = 0x20; c < 0x7F; c++)
        glyph_w[c - 0x20] = (uint8_t)gfx_GetCharWidth((char)c);
    gfx_SetMonospaceFont(UI_CHAR_W);
    gfx_SetTextTransparentColor(0);
    gfx_SetTextBGColor(0);
    gfx_SetDrawBuffer();
}

void ui_end(void)
{
    gfx_End();
}

void ui_begin_frame(void)
{
    gfx_SetDrawBuffer();
    gfx_FillScreen(C_BG);
}

void ui_end_frame(void)
{
    gfx_SwapDraw();
}

/* ---- text ------------------------------------------------------------- */

void ui_text_n(int x, int y, const char *s, uint16_t n, uint8_t color)
{
    int cell = UI_CHAR_W * text_scale;
    gfx_SetTextFGColor(color);
    for (uint16_t i = 0; i < n && s[i]; i++, x += cell) {
        char c = s[i];
        if (c < 0x20 || c > 0x7E)
            c = '?';
        uint8_t w = glyph_w[c - 0x20];
        int pad = w < UI_CHAR_W ? (UI_CHAR_W - w) / 2 * text_scale : 0;
        gfx_SetTextXY(x + pad, y);
        gfx_PrintChar(c);
    }
}

void ui_text(int x, int y, const char *s, uint8_t color)
{
    ui_text_n(x, y, s, 0xFFFF, color);
}

void ui_text_center(int y, const char *s, uint8_t color)
{
    int w = (int)strlen(s) * UI_CHAR_W;
    ui_text((UI_W - w) / 2, y, s, color);
}

void ui_text_right(int right_x, int y, const char *s, uint8_t color)
{
    ui_text(right_x - (int)strlen(s) * UI_CHAR_W, y, s, color);
}

uint16_t ui_wrap(int x, int y, uint8_t cols, uint16_t max_lines,
                 const char *s, uint8_t color)
{
    uint16_t n = (uint16_t)strlen(s);
    uint16_t lines = 0;

    while (n && lines < max_lines) {
        uint16_t adv;
        uint16_t len = wrap_next(s, n, cols, &adv);
        ui_text_n(x, y + lines * UI_LINE_H, s, len, color);
        s += adv;
        n -= adv;
        lines++;
    }
    return lines;
}

/* ---- chrome ----------------------------------------------------------- */

void ui_wifi_icon(int x, int y, uint8_t state, int8_t rssi)
{
    uint8_t bars = 0;
    uint8_t color = C_MUTED;

    if (state == CC_WIFI_CONNECTED) {
        color = C_ACCENT;
        bars = rssi > -55 ? 4 : rssi > -67 ? 3 : rssi > -75 ? 2 : 1;
    } else if (state == CC_WIFI_CONNECTING) {
        color = C_WARN;
        bars = 2;
    }

    for (uint8_t i = 0; i < 4; i++) {
        int h = 3 + i * 3;
        int bx = x + i * 4;
        int by = y + 12 - h;
        gfx_SetColor(i < bars ? color : C_BORDER);
        gfx_FillRectangle(bx, by, 3, h);
    }
}

/* The OS battery read touches the ADC, so cache it for 10 s. */
uint8_t ui_battery_level(bool *charging)
{
    static bool    valid;
    static uint8_t level;
    static bool    chg;
    static clock_t last;

    if (!valid || TICKS_SINCE(last) > MS_TO_TICKS(10000)) {
        level = boot_GetBatteryStatus();
        if (level > 4)
            level = 4;
        chg = boot_BatteryCharging() != 0;
        last = clock();
        valid = true;
    }
    if (charging)
        *charging = chg;
    return level;
}

void ui_battery_icon(int x, int y)
{
    bool charging;
    uint8_t level = ui_battery_level(&charging);
    uint8_t color = charging ? C_ACCENT : level <= 1 ? C_ERROR :
                    level == 2 ? C_WARN : C_ACCENT;

    /* 16x10 body plus a 2x4 terminal; four 3-px cells inside. */
    gfx_SetColor(C_MUTED);
    gfx_Rectangle(x, y, 16, 10);
    gfx_FillRectangle(x + 16, y + 3, 2, 4);
    for (uint8_t i = 0; i < 4; i++) {
        gfx_SetColor(i < level ? color : C_PANEL);
        gfx_FillRectangle(x + 2 + i * 3, y + 2, 2, 6);
    }
    if (charging) {
        /* Small bolt over the cells. */
        gfx_SetColor(C_WARN);
        gfx_Line(x + 9, y + 1, x + 6, y + 5);
        gfx_Line(x + 6, y + 5, x + 10, y + 5);
        gfx_Line(x + 10, y + 5, x + 7, y + 9);
    }
}

void ui_header(const char *title)
{
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(0, 0, UI_W, UI_HEADER_H);
    gfx_SetColor(C_BORDER);
    gfx_HorizLine(0, UI_HEADER_H, UI_W);

    ui_text(UI_MARGIN, 5, title, C_TEXT);

    int x = UI_W - UI_MARGIN - 18;
    ui_battery_icon(x, 4);

    x -= 4 + 15;
    ui_wifi_icon(x, 3, g_link.up ? g_link.wifi_state : CC_WIFI_OFF, g_rssi);

    /* Link dot: accent = ESP32 answering, error = not answering. */
    x -= 12;
    gfx_SetColor(g_link.up ? C_ACCENT : C_ERROR);
    gfx_FillCircle(x + 3, 9, 3);

    if (link_mode() == LINK_MODE_DEMO) {
        x -= 40;
        gfx_SetColor(C_WARN);
        gfx_FillRectangle(x, 4, 34, 11);
        ui_text(x + 1, 6, "DEMO", C_ON_ACCENT);
    }
}

void ui_softkeys(const char *f1, const char *f2, const char *f3,
                 const char *f4, const char *f5)
{
    const char *keys[5] = { f1, f2, f3, f4, f5 };

    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(0, UI_FOOTER_Y, UI_W, UI_FOOTER_H);
    gfx_SetColor(C_BORDER);
    gfx_HorizLine(0, UI_FOOTER_Y, UI_W);

    for (uint8_t i = 0; i < 5; i++) {
        int slot = i * 64;
        if (i)
            gfx_VertLine(slot, UI_FOOTER_Y + 4, UI_FOOTER_H - 8);
        if (!keys[i] || !keys[i][0])
            continue;
        int w = (int)strlen(keys[i]) * UI_CHAR_W;
        ui_text(slot + (64 - w) / 2, UI_FOOTER_Y + 6, keys[i], C_TEXT);
        gfx_SetColor(C_BORDER);
    }
}

void ui_list(int y, uint8_t rows, uint16_t count, uint16_t sel,
             uint16_t *top, ui_label_fn label, void *ctx)
{
    if (sel < *top)
        *top = sel;
    if (sel >= *top + rows)
        *top = sel - rows + 1;

    for (uint8_t r = 0; r < rows; r++) {
        uint16_t i = *top + r;
        if (i >= count)
            break;
        int ry = y + r * UI_ROW_H;
        const char *right = NULL;
        const char *text = label(i, ctx, &right);

        if (i == sel) {
            gfx_SetColor(C_SELECT);
            gfx_FillRectangle(0, ry, UI_W, UI_ROW_H);
            gfx_SetColor(C_ACCENT);
            gfx_FillRectangle(0, ry, 3, UI_ROW_H);
        }
        uint16_t max = right ? UI_COLS - (uint16_t)strlen(right) - 2 : UI_COLS - 1;
        ui_text_n(12, ry + 6, text, max, i == sel ? C_TEXT : C_TEXT);
        if (right)
            ui_text_right(UI_W - 10, ry + 6, right, C_MUTED);
    }

    if (count > rows) {
        int track = rows * UI_ROW_H;
        int bar = track * rows / count;
        if (bar < 6)
            bar = 6;
        int by = y + (track - bar) * *top / (count - rows);
        gfx_SetColor(C_BORDER);
        gfx_FillRectangle(UI_W - 3, y, 3, track);
        gfx_SetColor(C_MUTED);
        gfx_FillRectangle(UI_W - 3, by, 3, bar);
    }
}

/* ---- input ------------------------------------------------------------ */

uint8_t ui_poll_key(void)
{
    app_tick();
    return os_GetCSC();
}

uint8_t ui_wait_key(void)
{
    uint8_t k;
    while (!(k = ui_poll_key()))
        ;
    return k;
}

/* ---- dialogs ---------------------------------------------------------- */

static void dialog_box(const char *title, const char *body, int *body_y,
                       uint16_t *lines)
{
    const uint8_t cols = 32;

    /* Measure the wrapped body. */
    uint16_t count = 0, len = (uint16_t)strlen(body);
    const char *s = body;
    while (len && count < 8) {
        uint16_t adv;
        wrap_next(s, len, cols, &adv);
        s += adv;
        len -= adv;
        count++;
    }

    int h = 34 + count * UI_LINE_H + 10;
    int w = cols * UI_CHAR_W + 16;
    int x = (UI_W - w) / 2;
    int y = (UI_H - h) / 2;

    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(x, y, w, h);
    gfx_SetColor(C_ACCENT);
    gfx_Rectangle(x, y, w, h);
    gfx_FillRectangle(x, y, w, 2);
    ui_text(x + 8, y + 8, title, C_ACCENT);

    *body_y = y + 24;
    *lines = count;
    ui_wrap(x + 8, *body_y, cols, 8, body, C_TEXT);
}

/* Copy the visible screen into the draw buffer so dialogs overlay it. */
static void begin_overlay(void)
{
    gfx_SetDrawBuffer();
    gfx_Blit(gfx_screen);
}

void ui_busy(const char *msg)
{
    begin_overlay();
    int w = (int)strlen(msg) * UI_CHAR_W + 24;
    int x = (UI_W - w) / 2;
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(x, 104, w, 30);
    gfx_SetColor(C_ACCENT);
    gfx_Rectangle(x, 104, w, 30);
    ui_text(x + 12, 115, msg, C_TEXT);
    gfx_SwapDraw();
}

void ui_message(const char *title, const char *body)
{
    int by;
    uint16_t lines;

    begin_overlay();
    dialog_box(title, body, &by, &lines);
    ui_text_center(by + lines * UI_LINE_H + 2, "[enter] OK", C_MUTED);
    gfx_SwapDraw();

    for (;;) {
        uint8_t k = ui_wait_key();
        if (k == sk_Enter || k == sk_Clear || k == sk_Yequ || k == sk_Graph)
            break;
    }
}

bool ui_confirm(const char *title, const char *body)
{
    return ui_confirm_ex(title, body, "[enter] Yes  [clear] No");
}

/* Dialog box over the current screen; [enter]/[graph] = yes,
 * [clear]/[y=] = no. `keys` is the hint line, e.g. "[enter] Install". */
bool ui_confirm_ex(const char *title, const char *body, const char *keys)
{
    return ui_ask3(title, body, keys, false) == UI_YES;
}

/* Like ui_confirm_ex; with `del_key`, [del] answers UI_THIRD too. */
uint8_t ui_ask3(const char *title, const char *body, const char *keys, bool del_key)
{
    int by;
    uint16_t lines;

    begin_overlay();
    dialog_box(title, body, &by, &lines);
    ui_text_center(by + lines * UI_LINE_H + 2, keys, C_MUTED);
    gfx_SwapDraw();

    for (;;) {
        uint8_t k = ui_wait_key();
        if (k == sk_Enter || k == sk_Graph)
            return UI_YES;
        if (k == sk_Clear || k == sk_Yequ)
            return UI_NO;
        if (del_key && k == sk_Del)
            return UI_THIRD;
    }
}

bool ui_prompt_text(const char *title, const char *label, char *buf,
                    uint16_t cap, bool masked)
{
    return ui_prompt_text_ex(title, label, buf, cap, masked, INPUT_LOWER);
}

bool ui_prompt_text_ex(const char *title, const char *label, char *buf,
                       uint16_t cap, bool masked, uint8_t mode)
{
    textfield_t tf;
    bool show = !masked;
    char start[64];

    /* tf_init clears the buffer: keep the starting text (e.g. a name). */
    strncpy(start, buf, sizeof start - 1);
    start[sizeof start - 1] = '\0';
    tf_init(&tf, buf, cap);
    tf_set(&tf, start);
    memset(start, 0, sizeof start);
    tf.masked = masked;
    tf.mode = mode;

    for (;;) {
        ui_begin_frame();
        ui_header(title);
        uint16_t l = ui_wrap(UI_MARGIN, UI_BODY_Y + 6, UI_COLS, 3, label,
                             C_MUTED);
        tf_draw(&tf, UI_MARGIN, UI_BODY_Y + 12 + l * UI_LINE_H, UI_COLS - 1,
                6, true);
        ui_text(UI_MARGIN, UI_FOOTER_Y - 34, "[alpha] abc/ABC/123  [del] erase",
                C_MUTED);
        ui_text(UI_MARGIN, UI_FOOTER_Y - 22, "[X,T,0,n] space  [enter] done",
                C_MUTED);
        ui_softkeys("Cancel", masked ? (show ? "Hide" : "Show") : "",
                    tf_mode_label(&tf), "", "OK");
        ui_end_frame();

        uint8_t k = ui_wait_key();
        if (k == sk_Yequ)
            return false;
        if (k == sk_Graph)
            return true;
        if (k == sk_Window && masked) {
            show = !show;
            tf.masked = !show;
            continue;
        }
        if (k == sk_Zoom)
            k = sk_Alpha;

        uint8_t res = tf_key(&tf, k);
        if (res == INPUT_SUBMIT)
            return true;
        if (res == INPUT_CANCEL)
            return false;
    }
}
