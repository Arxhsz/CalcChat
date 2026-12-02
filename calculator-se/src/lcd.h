/* 96x64 monochrome drawing into plotSScreen, 3x5 font in 4x6 cells:
 * 24 columns x 10 rows. Mirrors the CE app's screen layout. */
#ifndef SE_LCD_H
#define SE_LCD_H

#include <stdint.h>
#include <stdbool.h>

#define LCD_W 96
#define LCD_H 64
#define CH_W  4
#define CH_H  6
#define COLS  24

void lcd_clear(void);
void lcd_show(void);
void lcd_fill(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on);
void lcd_invert(uint8_t x, uint8_t y, uint8_t w, uint8_t h);
void lcd_hline(uint8_t x, uint8_t y, uint8_t w);
void lcd_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h);
/* Text at pixel x,y; returns x after the text. scale 1 or 2. */
uint8_t lcd_text(uint8_t x, uint8_t y, const char *s);
uint8_t lcd_textn(uint8_t x, uint8_t y, const char *s, uint8_t n);
uint8_t lcd_text2(uint8_t x, uint8_t y, const char *s);
void lcd_center(uint8_t y, const char *s);

#endif
