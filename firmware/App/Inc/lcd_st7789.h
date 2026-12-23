/* lcd_st7789.h - 240x240 ST7789V3 on the RT-Spark FSMC 8-bit bus, RGB565 text/rectangle drawing. */
#ifndef LCD_ST7789_H
#define LCD_ST7789_H

#include <stdint.h>

#define LCD_W 240
#define LCD_H 240

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define C_BLACK   0x0000
#define C_WHITE   0xFFFF
#define C_RED     RGB565(230, 40, 40)
#define C_GREEN   RGB565(40, 200, 80)
#define C_BLUE    RGB565(50, 110, 230)
#define C_AMBER   RGB565(255, 170, 0)
#define C_GREY    RGB565(120, 120, 120)
#define C_DKGREY  RGB565(40, 40, 48)
#define C_CYAN    RGB565(0, 190, 210)

/* FSMC + reset + init sequence. Returns the 24-bit ID read with command 0x04
 * (0x81B3 expected for the ST7789V3 per the RT-Thread BSP), or 0 if the bus reads nothing. */
uint32_t lcd_init(void);
void lcd_backlight(int on);
void lcd_fill(uint16_t color);
void lcd_fill_rect(int x, int y, int w, int h, uint16_t color);
/* 5x7 font in a 6x8 cell, scaled by `scale`. Returns the x after the text. */
int lcd_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg);
/* Text padded with background up to `width` pixels (clears old, longer text). */
void lcd_text_field(int x, int y, int width, const char *s, int scale, uint16_t fg, uint16_t bg);

#endif
