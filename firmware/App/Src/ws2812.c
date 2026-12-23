/*
 * ws2812.c - WS2812B driver: each bit is one 1.25 us PWM period of TIM3 (84 MHz / 105 = 800 kHz),
 * the duty cycle (0.4 us = "0", 0.8 us = "1") is streamed into CCR2 by DMA1 Stream5 Channel5.
 * 50 zero-duty periods at the end give the >50 us reset (latch) time. Colour order GRB.
 * Timer/DMA choice from the RT-Spark BSP drv_matrix_led.c; this is a new HAL implementation.
 */
#include "ws2812.h"

#include <string.h>

#include "board_pins.h"

#define PERIOD   105
#define T0H      34
#define T1H      67
#define RESET_SLOTS 50
#define BUF_LEN  (MATRIX_LED_COUNT * 24 + RESET_SLOTS)

static TIM_HandleTypeDef htim3;
static DMA_HandleTypeDef hdma;
static uint8_t grb[MATRIX_LED_COUNT][3];
static uint16_t pwm_buf[BUF_LEN];   /* main SRAM (DMA cannot reach CCM) */
static volatile int busy;

int ws2812_count(void) { return MATRIX_LED_COUNT; }

int ws2812_init(void)
{
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_TIM3_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();

  g.Pin = MATRIX_DIN_PIN;
  g.Mode = GPIO_MODE_AF_PP;
  g.Pull = GPIO_PULLDOWN;
  g.Speed = GPIO_SPEED_FREQ_HIGH;
  g.Alternate = GPIO_AF2_TIM3;
  HAL_GPIO_Init(MATRIX_DIN_PORT, &g);

  GPIO_InitTypeDef en = {0};
  en.Pin = MATRIX_EN_PIN;
  en.Mode = GPIO_MODE_OUTPUT_PP;
  en.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_WritePin(MATRIX_EN_PORT, MATRIX_EN_PIN, GPIO_PIN_RESET);   /* enable (active low) */
  HAL_GPIO_Init(MATRIX_EN_PORT, &en);

  hdma.Instance = DMA1_Stream5;
  hdma.Init.Channel = DMA_CHANNEL_5;
  hdma.Init.Direction = DMA_MEMORY_TO_PERIPH;
  hdma.Init.PeriphInc = DMA_PINC_DISABLE;
  hdma.Init.MemInc = DMA_MINC_ENABLE;
  hdma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
  hdma.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
  hdma.Init.Mode = DMA_NORMAL;
  hdma.Init.Priority = DMA_PRIORITY_HIGH;
  hdma.Init.FIFOMode = DMA_FIFOMODE_DISABLE;
  if (HAL_DMA_Init(&hdma) != HAL_OK)
    return 0;
  __HAL_LINKDMA(&htim3, hdma[TIM_DMA_ID_CC2], hdma);
  HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 6, 0);
  HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);

  htim3.Instance = TIM3;
  htim3.Init.Prescaler = 0;
  htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim3.Init.Period = PERIOD - 1;
  htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_PWM_Init(&htim3) != HAL_OK)
    return 0;
  TIM_OC_InitTypeDef oc = {0};
  oc.OCMode = TIM_OCMODE_PWM1;
  oc.Pulse = 0;
  oc.OCPolarity = TIM_OCPOLARITY_HIGH;
  oc.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &oc, TIM_CHANNEL_2) != HAL_OK)
    return 0;
  memset(grb, 0, sizeof grb);
  return ws2812_show();
}

void ws2812_set(int i, uint8_t r, uint8_t g, uint8_t b)
{
  if (i < 0 || i >= MATRIX_LED_COUNT)
    return;
  grb[i][0] = g;
  grb[i][1] = r;
  grb[i][2] = b;
}

void ws2812_fill(uint8_t r, uint8_t g, uint8_t b)
{
  for (int i = 0; i < MATRIX_LED_COUNT; i++)
    ws2812_set(i, r, g, b);
}

int ws2812_show(void)
{
  if (busy)
    return 0;
  int k = 0;
  for (int i = 0; i < MATRIX_LED_COUNT; i++)
    for (int c = 0; c < 3; c++)
      for (int bit = 7; bit >= 0; bit--)
        pwm_buf[k++] = (grb[i][c] >> bit) & 1 ? T1H : T0H;
  while (k < BUF_LEN)
    pwm_buf[k++] = 0;
  busy = 1;
  if (HAL_TIM_PWM_Start_DMA(&htim3, TIM_CHANNEL_2, (uint32_t *)pwm_buf, BUF_LEN) != HAL_OK) {
    busy = 0;
    return 0;
  }
  return 1;
}

void HAL_TIM_PWM_PulseFinishedCallback(TIM_HandleTypeDef *htim)
{
  if (htim->Instance == TIM3) {
    HAL_TIM_PWM_Stop_DMA(&htim3, TIM_CHANNEL_2);
    busy = 0;
  }
}

void DMA1_Stream5_IRQHandler(void) { HAL_DMA_IRQHandler(&hdma); }
