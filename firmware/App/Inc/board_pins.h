/*
 * board_pins.h - RT-Spark (STM32F407ZGT6) pin map of the parts this firmware uses (carried over from Lab 4).
 *
 * Sources (verify against the schematic of YOUR board revision before trusting a row):
 *   [BSP]  RT-Thread bsp/stm32/stm32f407-rt-spark: board/Kconfig, board/CubeMX_Config/CubeMX_Config.ioc,
 *          board/ports/lcd/drv_lcd.c, board/ports/spi_flash_init.c, board/ports/led_matrix/drv_matrix_led.c
 *   [SDK]  RT-Thread-Studio/sdk-bsp-stm32f407-spark projects/: 02_basic_led_blink, 02_basic_key,
 *          02_basic_irq_beep, 02_basic_ir (README), 03_driver_lcd, 03_driver_temp_humi, 03_driver_als_ps
 *   [LAB3] verified on this board in Lab 3 (ICM20608 WHO_AM_I 0xAF on PF0/PF1, RW007 on SPI2)
 *
 * Every pin marked "verify" is reported by the diagnostic mode, so a wrong row shows up
 * as a failed self-test instead of silently wrong data.
 */
#ifndef BOARD_PINS_H
#define BOARD_PINS_H

#include "stm32f4xx_hal.h"

/* ---- LEDs: active LOW [SDK 02_basic_led_blink: "PIN_LOW ... LED on"] ---- */
#define LED_R_PORT        GPIOF
#define LED_R_PIN         GPIO_PIN_12
#define LED_B_PORT        GPIOF          /* README calls it green, the macro calls it blue */
#define LED_B_PIN         GPIO_PIN_11

/* ---- Buzzer: PB0, HIGH = on [SDK 02_basic_irq_beep: GET_PIN(B, 0)] ---- */
#define BEEP_PORT         GPIOB
#define BEEP_PIN          GPIO_PIN_0
#define BEEP_DEFAULT_VOLUME 15     /* % duty of the 20 kHz PWM on TIM8_CH2N (100 = full loudness) */

/* ---- Keys: pull-up, pressed = LOW [SDK 02_basic_key, 02_basic_irq_beep] ---- */
#define KEY_UP_PORT       GPIOC          /* KEY_UP / WK_UP */
#define KEY_UP_PIN        GPIO_PIN_5
#define KEY_DOWN_PORT     GPIOC          /* KEY1 */
#define KEY_DOWN_PIN      GPIO_PIN_1
#define KEY_LEFT_PORT     GPIOC          /* KEY0 */
#define KEY_LEFT_PIN      GPIO_PIN_0
#define KEY_RIGHT_PORT    GPIOC          /* KEY2 */
#define KEY_RIGHT_PIN     GPIO_PIN_4

/* ---- Software I2C buses [BSP Kconfig] ----
 * Bus "I2C2": SCL PF1, SDA PF0 - ICM20608 (0x68/0x69), AP3216C (0x1E), ES8388 codec (0x10)
 * Bus "I2C3": SCL PE0, SDA PE1 - AHT10/AHT21 (0x38) */
#define I2C2_SCL_PORT     GPIOF
#define I2C2_SCL_PIN      GPIO_PIN_1
#define I2C2_SDA_PORT     GPIOF
#define I2C2_SDA_PIN      GPIO_PIN_0
#define I2C3_SCL_PORT     GPIOE
#define I2C3_SCL_PIN      GPIO_PIN_0
#define I2C3_SDA_PORT     GPIOE
#define I2C3_SDA_PIN      GPIO_PIN_1

#define ICM20608_ADDR_A   0x68
#define ICM20608_ADDR_B   0x69
#define AP3216C_ADDR      0x1E
#define AHT10_ADDR        0x38
#define ES8388_ADDR       0x10

/* ---- LCD: ST7789V3 240x240, FSMC bank 1 NE3 (PG10), 8-bit bus, A18 (PD13) = D/C [BSP drv_lcd.c] ----
 * Data D0..D7 = PD14 PD15 PD0 PD1 PE7 PE8 PE9 PE10, NOE PD4, NWE PD5. */
#define LCD_BASE_ADDR     ((uint32_t)(0x68000000u | 0x0003FFFEu))   /* A18 = 0 -> command */
#define LCD_RST_PORT      GPIOD
#define LCD_RST_PIN       GPIO_PIN_3
#define LCD_BL_PORT       GPIOF          /* backlight, driven as a plain GPIO (BSP: "PWM14 not working") */
#define LCD_BL_PIN        GPIO_PIN_9

/* ---- RGB LED matrix: 19 x WS2812B, GRB order, TIM3_CH2 on PA7 + DMA1 Stream5 Ch5,
 *      enable PF2 active LOW [BSP/SDK drv_matrix_led.c] ---- */
#define MATRIX_LED_COUNT  19
#define MATRIX_EN_PORT    GPIOF
#define MATRIX_EN_PIN     GPIO_PIN_2
#define MATRIX_DIN_PORT   GPIOA
#define MATRIX_DIN_PIN    GPIO_PIN_7

/* ---- SPI2 bus: RW007 Wi-Fi (CS PF10) and W25Q64/128 flash (CS PB12) [BSP, LAB3] ----
 * The pins are configured by CubeMX (Core/Src/spi.c, gpio.c, main.h). */

/* ---- RTC: LSE 32.768 kHz on PC14/PC15 [BSP board.c] ---- */

#endif /* BOARD_PINS_H */
