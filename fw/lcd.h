#pragma once
#include <stdint.h>
extern uint16_t lcd_id;
void lcd_init(void);
void lcd_fill(int x,int y,int w,int h,uint16_t c);
void lcd_bits(int x,int y,const uint8_t*p,int h,uint16_t fg,uint16_t bg);
void lcd_text(int x,int y,const char*s,uint16_t fg,uint16_t bg);
// Цвета этого дисплея: красный в младших битах
#define C_BLACK 0x0000
#define C_WHITE 0xFFFF
#define C_YELLOW 0x07FF
#define C_GREEN 0x07E0
#define C_RED 0x001F
#define C_CYAN 0xFFE0
#define C_PINK 0xB35F
#define C_LRED 0x841E
#define C_GRID 0x5ACB
#define C_FRAME 0xDEFB
#define C_TEXT 0xF79E
#define C_ORANGE 0x053F
