/*
 * audio_in.c - see audio_in.h. Register values from tools/mictest (tested on the board); the codec sequence
 * follows RT-Thread's drv_es8388.c (Apache-2.0, knowledge only, no code copied) and the ES8388 datasheet.
 */
#include "audio_in.h"

#include "board_pins.h"
#include "bsp.h"
#include "soft_i2c.h"

static int16_t dma_buf[2][AUDIO_BLOCK * 2];   /* main SRAM: DMA cannot reach the CCM */
static const uint16_t zero_word = 0;
static TaskHandle_t task;
static volatile uint32_t last_half, last_us, errors;
static int gain_db = 24;

static void stream_off(DMA_Stream_TypeDef *s)
{
  s->CR &= ~DMA_SxCR_EN;
  while (s->CR & DMA_SxCR_EN) {
  }
  s->CR = 0;
}

static void pins_and_clock(void)
{
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_SPI3_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();
  g.Mode = GPIO_MODE_AF_PP;
  g.Speed = GPIO_SPEED_FREQ_HIGH;
  g.Alternate = GPIO_AF6_SPI3;
  g.Pin = GPIO_PIN_7;
  HAL_GPIO_Init(GPIOC, &g);
  g.Pin = GPIO_PIN_15;
  HAL_GPIO_Init(GPIOA, &g);
  g.Pin = GPIO_PIN_3 | GPIO_PIN_5;
  HAL_GPIO_Init(GPIOB, &g);
  g.Alternate = 7;                               /* AF7 = I2S3ext_SD */
  g.Pin = GPIO_PIN_4;
  HAL_GPIO_Init(GPIOB, &g);

  /* PLLI2S: 2 MHz (HSE 8 MHz / 4, or HSI 16 MHz / 8) x 129 / 3 = 86 MHz */
  RCC->CFGR &= ~RCC_CFGR_I2SSRC;
  RCC->CR &= ~RCC_CR_PLLI2SON;
  RCC->PLLI2SCFGR = (129u << RCC_PLLI2SCFGR_PLLI2SN_Pos) | (3u << RCC_PLLI2SCFGR_PLLI2SR_Pos);
  RCC->CR |= RCC_CR_PLLI2SON;
  while (!(RCC->CR & RCC_CR_PLLI2SRDY)) {
  }
}

void audio_in_start(TaskHandle_t notify)
{
  static int configured;
  task = notify;
  if (!configured) {
    pins_and_clock();
    configured = 1;
  }
  HAL_NVIC_DisableIRQ(DMA1_Stream2_IRQn);
  SPI3->I2SCFGR &= ~SPI_I2SCFGR_I2SE;
  I2S3ext->I2SCFGR &= ~SPI_I2SCFGR_I2SE;
  stream_off(DMA1_Stream2);
  stream_off(DMA1_Stream7);
  DMA1->LIFCR = 0x3Fu << 16;                     /* stream 2 flags */
  DMA1->HIFCR = 0x3Fu << 22;                     /* stream 7 flags */

  SPI3->I2SPR = SPI_I2SPR_MCKOE | SPI_I2SPR_ODD | 10u;
  SPI3->I2SCFGR = SPI_I2SCFGR_I2SMOD | (2u << SPI_I2SCFGR_I2SCFG_Pos);      /* master transmit, 16-bit Philips */
  I2S3ext->I2SPR = 2u;
  I2S3ext->I2SCFGR = SPI_I2SCFGR_I2SMOD | (1u << SPI_I2SCFGR_I2SCFG_Pos);   /* slave receive */
  (void)I2S3ext->DR;
  (void)I2S3ext->SR;

  DMA1_Stream7->PAR = (uint32_t)&SPI3->DR;       /* SPI3_TX: channel 0 */
  DMA1_Stream7->M0AR = (uint32_t)&zero_word;
  DMA1_Stream7->NDTR = 1;
  DMA1_Stream7->CR = DMA_SxCR_DIR_0 | DMA_SxCR_CIRC | DMA_SxCR_PSIZE_0 | DMA_SxCR_MSIZE_0;

  DMA1_Stream2->PAR = (uint32_t)&I2S3ext->DR;    /* I2S3_EXT_RX: channel 2 */
  DMA1_Stream2->M0AR = (uint32_t)dma_buf;
  DMA1_Stream2->NDTR = 2u * AUDIO_BLOCK * 2u;
  DMA1_Stream2->CR = (2u << DMA_SxCR_CHSEL_Pos) | DMA_SxCR_MINC | DMA_SxCR_PSIZE_0 | DMA_SxCR_MSIZE_0 |
                     DMA_SxCR_PL_1 | DMA_SxCR_CIRC | DMA_SxCR_HTIE | DMA_SxCR_TCIE | DMA_SxCR_TEIE;

  /* Priority 6: may call FreeRTOS (limit 5). Same level as the matrix DMA. */
  HAL_NVIC_SetPriority(DMA1_Stream2_IRQn, 6, 0);
  HAL_NVIC_ClearPendingIRQ(DMA1_Stream2_IRQn);
  HAL_NVIC_EnableIRQ(DMA1_Stream2_IRQn);

  DMA1_Stream7->CR |= DMA_SxCR_EN;
  DMA1_Stream2->CR |= DMA_SxCR_EN;
  SPI3->CR2 |= SPI_CR2_TXDMAEN;
  I2S3ext->CR2 |= SPI_CR2_RXDMAEN;
  I2S3ext->I2SCFGR |= SPI_I2SCFGR_I2SE;          /* slave first: it starts with the left slot */
  SPI3->I2SCFGR |= SPI_I2SCFGR_I2SE;
}

void DMA1_Stream2_IRQHandler(void)
{
  uint32_t f = DMA1->LISR;
  DMA1->LIFCR = f & (0x3Fu << 16);
  if (f & DMA_LISR_TEIF2)
    errors++;
  if (I2S3ext->SR & SPI_SR_OVR) {
    (void)I2S3ext->DR;                           /* DR then SR clears the flag */
    (void)I2S3ext->SR;
    errors++;
  }
  if (!(f & (DMA_LISR_HTIF2 | DMA_LISR_TCIF2)))
    return;
  last_half = (f & DMA_LISR_TCIF2) ? 1u : 0u;
  last_us = bsp_micros();
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(task, &woken);
  portYIELD_FROM_ISR(woken);
}

const int16_t *audio_in_block(uint32_t *t_us)
{
  *t_us = last_us;
  return dma_buf[last_half];
}

uint32_t audio_in_dma_errors(void) { return errors; }

/* ------------------------------------------------------------------- ES8388 ---- */
static int reg(uint8_t r, uint8_t v) { return soft_i2c_write_reg(SOFT_I2C2, ES8388_ADDR, r, v); }

int es8388_get_gain(void) { return gain_db; }

int es8388_set_gain(int db)
{
  if (db < 0) db = 0;
  if (db > 24) db = 24;
  gain_db = db / 3 * 3;
  uint8_t g = (uint8_t)(gain_db / 3);
  return reg(0x09, (uint8_t)(g << 4 | g));       /* microphone gain left and right */
}

int es8388_init(void)
{
  static const uint8_t seq[][2] = {
    {0x19, 0x04}, {0x01, 0x50}, {0x02, 0x00}, {0x08, 0x00}, {0x04, 0xC0}, {0x00, 0x12},
    {0x17, 0x18}, {0x18, 0x02}, {0x2B, 0x80},
    {0x03, 0xFF},                                /* ADC off while it is configured */
    {0x0A, 0x00},                                /* LIN1 / RIN1 = on-board microphone */
    {0x0B, 0x02}, {0x0C, 0x0C}, {0x0D, 0x02},    /* 16-bit I2S, MCLK / LRCK = 256 */
    {0x10, 0x00}, {0x11, 0x00},                  /* digital volume 0 dB */
    {0x02, 0xF0}, {0x02, 0x00}, {0x03, 0x00}};   /* restart the state machine, ADC on */
  int ok = 1;
  for (unsigned i = 0; i < sizeof seq / sizeof seq[0]; i++)
    ok &= reg(seq[i][0], seq[i][1]);
  return ok & es8388_set_gain(gain_db);
}
