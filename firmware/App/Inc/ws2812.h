/* ws2812.h - on-board 19-LED WS2812B RGB matrix (TIM3_CH2 PWM on PA7 + DMA1 Stream5). */
#ifndef WS2812_H
#define WS2812_H

#include <stdint.h>

int ws2812_init(void);                                         /* 1 on success */
void ws2812_set(int index, uint8_t r, uint8_t g, uint8_t b);  /* into the frame buffer */
void ws2812_fill(uint8_t r, uint8_t g, uint8_t b);
int ws2812_show(void);   /* starts a DMA transfer (~0.7 ms); returns 0 if the previous one is still busy */
int ws2812_count(void);

#endif
