#include <string.h>
#include "lcd.h"
#include "os.h"

extern const uint16_t font3x5[95];

void lcd_clear(void)
{
    memset(PLOT_BUF, 0, 768);
}

void lcd_show(void)
{
    os_grbufcpy();
}

static void px(uint8_t x, uint8_t y, bool on)
{
    if (x >= LCD_W || y >= LCD_H)
        return;
    uint8_t *p = PLOT_BUF + y * 12 + (x >> 3);
    uint8_t m = 0x80 >> (x & 7);
    if (on)
        *p |= m;
    else
        *p &= (uint8_t)~m;
}

void lcd_fill(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on)
{
    for (uint8_t j = 0; j < h; j++)
        for (uint8_t i = 0; i < w; i++)
            px(x + i, y + j, on);
}

void lcd_invert(uint8_t x, uint8_t y, uint8_t w, uint8_t h)
{
    for (uint8_t j = 0; j < h; j++) {
        uint8_t yy = y + j;
        if (yy >= LCD_H)
            break;
        for (uint8_t i = 0; i < w; i++) {
            uint8_t xx = x + i;
            if (xx < LCD_W)
                PLOT_BUF[yy * 12 + (xx >> 3)] ^= 0x80 >> (xx & 7);
        }
    }
}

void lcd_hline(uint8_t x, uint8_t y, uint8_t w)
{
    lcd_fill(x, y, w, 1, true);
}

void lcd_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h)
{
    lcd_fill(x, y, w, 1, true);
    lcd_fill(x, y + h - 1, w, 1, true);
    lcd_fill(x, y, 1, h, true);
    lcd_fill(x + w - 1, y, 1, h, true);
}

static void glyph(uint8_t x, uint8_t y, char c, uint8_t scale)
{
    uint8_t ch = (uint8_t)c;
    if (ch < 32 || ch > 126)
        ch = '?';
    uint16_t g = font3x5[ch - 32];
    for (uint8_t row = 0; row < 5; row++)
        for (uint8_t col = 0; col < 3; col++)
            if (g & (0x4000 >> (row * 3 + col))) {
                if (scale == 1)
                    px(x + col, y + row, true);
                else
                    lcd_fill(x + col * 2, y + row * 2, 2, 2, true);
            }
}

uint8_t lcd_textn(uint8_t x, uint8_t y, const char *s, uint8_t n)
{
    while (n-- && *s && x < LCD_W) {
        glyph(x, y, *s++, 1);
        x += CH_W;
    }
    return x;
}

uint8_t lcd_text(uint8_t x, uint8_t y, const char *s)
{
    return lcd_textn(x, y, s, 255);
}

uint8_t lcd_text2(uint8_t x, uint8_t y, const char *s)
{
    while (*s && x < LCD_W) {
        glyph(x, y, *s++, 2);
        x += 8;
    }
    return x;
}

void lcd_center(uint8_t y, const char *s)
{
    uint8_t n = (uint8_t)strlen(s);
    if (n > COLS)
        n = COLS;
    lcd_textn((LCD_W - n * CH_W) / 2, y, s, n);
}
