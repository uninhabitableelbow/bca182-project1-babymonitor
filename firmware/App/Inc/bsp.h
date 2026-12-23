/* bsp.h - RT-Spark board support: simple GPIO devices and time bases. */
#ifndef BSP_H
#define BSP_H

#include <stdint.h>

/* Called once from main() before the scheduler starts. */
void bsp_init(void);

/* TIM2: free-running 32-bit, 1 MHz. Also the FreeRTOS run-time-stats clock. */
void bsp_timebase_us_init(void);
uint32_t bsp_micros(void);

/* DWT cycle counter (168 MHz) for inference timing. */
void bsp_cycles_init(void);
uint32_t bsp_cycles(void);
#define BSP_CYCLES_PER_US 168u

typedef enum { LED_RED = 0, LED_BLUE = 1 } bsp_led_t;
void bsp_led(bsp_led_t led, int on);
void bsp_buzzer(int on);
void bsp_buzzer_volume(int percent);   /* 0..100 % PWM duty; console 'volume' */
int bsp_buzzer_get_volume(void);

typedef enum { KEY_UP = 0, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_COUNT } bsp_key_t;
int bsp_key_pressed(bsp_key_t key);   /* raw level, 1 = pressed */
const char *bsp_key_name(bsp_key_t key);

/* Busy-wait (only for short, sub-millisecond bus timing). */
void bsp_delay_us(uint32_t us);

#endif
