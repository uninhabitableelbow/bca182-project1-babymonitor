/* Records 1.5 s of 16 kHz stereo (left = LIN, right = RIN) from the ES8388 and sends it raw.
 * Commands (460800 baud): 'r' record and send, '1' on-board mic, '2' 3.5 mm jack mic,
 * 'd' on-board mic as a differential pair, '0'..  gain with '+' / '-'.
 * Codec values follow RT-Thread's drv_es8388.c (Apache-2.0) and the ES8388 datasheet. */
#include <stdio.h>
#include <string.h>
#include "stm32f4xx_hal.h"

void SysTick_Handler(void) { HAL_IncTick(); }
#define FRAMES 24000u
static int16_t rec[FRAMES * 2];
static const uint16_t zero = 0;
static UART_HandleTypeDef u1;

static void say(const char *s) { HAL_UART_Transmit(&u1, (const uint8_t *)s, (uint16_t)strlen(s), 1000); }

static void clock_init(void)
{
  RCC_OscInitTypeDef o = {0}; RCC_ClkInitTypeDef c = {0};
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
  o.OscillatorType = RCC_OSCILLATORTYPE_HSE; o.HSEState = RCC_HSE_ON;
  o.PLL.PLLState = RCC_PLL_ON; o.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  o.PLL.PLLM = 4; o.PLL.PLLN = 168; o.PLL.PLLP = RCC_PLLP_DIV2; o.PLL.PLLQ = 7;
  if (HAL_RCC_OscConfig(&o) != HAL_OK) for (;;) { }
  c.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  c.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK; c.AHBCLKDivider = RCC_SYSCLK_DIV1;
  c.APB1CLKDivider = RCC_HCLK_DIV4; c.APB2CLKDivider = RCC_HCLK_DIV2;
  HAL_RCC_ClockConfig(&c, FLASH_LATENCY_5);
}

/* bit-banged I2C: SCL PF1, SDA PF0 */
static void w(void) { for (volatile int i = 0; i < 200; i++) { } }
static void scl(int v) { HAL_GPIO_WritePin(GPIOF, GPIO_PIN_1, v ? GPIO_PIN_SET : GPIO_PIN_RESET); w(); }
static void sda(int v) { HAL_GPIO_WritePin(GPIOF, GPIO_PIN_0, v ? GPIO_PIN_SET : GPIO_PIN_RESET); w(); }
static int wb(uint8_t b)
{
  for (int i = 7; i >= 0; i--) { sda((b >> i) & 1); scl(1); scl(0); }
  sda(1); scl(1);
  int ack = HAL_GPIO_ReadPin(GPIOF, GPIO_PIN_0) == GPIO_PIN_RESET;
  scl(0);
  return ack;
}
static int reg(uint8_t r, uint8_t v)
{
  sda(1); scl(1); sda(0); scl(0);
  int ok = wb(0x10 << 1) && wb(r) && wb(v);
  sda(0); scl(1); sda(1);
  return ok;
}

/* I2S3 master TX (sends zeros, makes MCLK/BCLK/LRCK) + I2S3ext slave RX. Fs = 86 MHz / 256 / 21 = 15997 Hz */
static void i2s_init(void)
{
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_GPIOB_CLK_ENABLE(); __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_SPI3_CLK_ENABLE(); __HAL_RCC_DMA1_CLK_ENABLE();
  g.Mode = GPIO_MODE_AF_PP; g.Speed = GPIO_SPEED_FREQ_HIGH; g.Alternate = GPIO_AF6_SPI3;
  g.Pin = GPIO_PIN_7;  HAL_GPIO_Init(GPIOC, &g);                 /* MCK */
  g.Pin = GPIO_PIN_15; HAL_GPIO_Init(GPIOA, &g);                 /* WS */
  g.Pin = GPIO_PIN_3 | GPIO_PIN_5; HAL_GPIO_Init(GPIOB, &g);     /* CK, SD */
  g.Alternate = 7 /* AF7 I2S3ext */; g.Pin = GPIO_PIN_4; HAL_GPIO_Init(GPIOB, &g);   /* ext_SD */

  RCC->CFGR &= ~RCC_CFGR_I2SSRC;
  RCC->CR &= ~RCC_CR_PLLI2SON;
  RCC->PLLI2SCFGR = (129u << RCC_PLLI2SCFGR_PLLI2SN_Pos) | (3u << RCC_PLLI2SCFGR_PLLI2SR_Pos);
  RCC->CR |= RCC_CR_PLLI2SON;
  while (!(RCC->CR & RCC_CR_PLLI2SRDY)) { }

  SPI3->I2SPR = SPI_I2SPR_MCKOE | SPI_I2SPR_ODD | 10u;
  SPI3->I2SCFGR = SPI_I2SCFGR_I2SMOD | (2u << SPI_I2SCFGR_I2SCFG_Pos);
  I2S3ext->I2SPR = 2u;
  I2S3ext->I2SCFGR = SPI_I2SCFGR_I2SMOD | (1u << SPI_I2SCFGR_I2SCFG_Pos);

  DMA1_Stream7->PAR = (uint32_t)&SPI3->DR;                       /* SPI3_TX: stream 7 channel 0 */
  DMA1_Stream7->M0AR = (uint32_t)&zero;
  DMA1_Stream7->NDTR = 1;
  DMA1_Stream7->CR = DMA_SxCR_DIR_0 | DMA_SxCR_CIRC | DMA_SxCR_PSIZE_0 | DMA_SxCR_MSIZE_0;
  DMA1_Stream7->CR |= DMA_SxCR_EN;
  SPI3->CR2 |= SPI_CR2_TXDMAEN;
  I2S3ext->CR2 |= SPI_CR2_RXDMAEN;
  I2S3ext->I2SCFGR |= SPI_I2SCFGR_I2SE;
  SPI3->I2SCFGR |= SPI_I2SCFGR_I2SE;
}

static void record(void)
{
  DMA1_Stream2->CR = 0;
  while (DMA1_Stream2->CR & DMA_SxCR_EN) { }
  DMA1->LIFCR = 0x3Fu << 16;
  (void)I2S3ext->DR; (void)I2S3ext->SR;
  while (GPIOA->IDR & GPIO_PIN_15) { }                           /* start on a left slot: WS high -> low */
  while (!(GPIOA->IDR & GPIO_PIN_15)) { }
  DMA1_Stream2->PAR = (uint32_t)&I2S3ext->DR;                    /* I2S3_EXT_RX: stream 2 channel 2 */
  DMA1_Stream2->M0AR = (uint32_t)rec;
  DMA1_Stream2->NDTR = FRAMES * 2;
  DMA1_Stream2->CR = (2u << DMA_SxCR_CHSEL_Pos) | DMA_SxCR_MINC | DMA_SxCR_PSIZE_0 | DMA_SxCR_MSIZE_0 | DMA_SxCR_PL_1;
  uint32_t t0 = HAL_GetTick();
  DMA1_Stream2->CR |= DMA_SxCR_EN;
  while (!(DMA1->LISR & DMA_LISR_TCIF2) && HAL_GetTick() - t0 < 4000) { }
  uint32_t ms = HAL_GetTick() - t0;
  char s[64];
  snprintf(s, sizeof s, "REC frames=%u ms=%lu left=%lu\n", FRAMES, (unsigned long)ms, (unsigned long)DMA1_Stream2->NDTR);
  say(s);
  for (uint32_t i = 0; i < sizeof rec; i += 8000)
    HAL_UART_Transmit(&u1, (uint8_t *)rec + i, 8000, 2000);
  say("\nEND\n");
}

int main(void)
{
  HAL_Init(); clock_init();
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_GPIOF_CLK_ENABLE(); __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_USART1_CLK_ENABLE();
  HAL_GPIO_WritePin(GPIOF, GPIO_PIN_0 | GPIO_PIN_1, GPIO_PIN_SET);
  g.Mode = GPIO_MODE_OUTPUT_OD; g.Pull = GPIO_PULLUP; g.Pin = GPIO_PIN_0 | GPIO_PIN_1; HAL_GPIO_Init(GPIOF, &g);
  g.Mode = GPIO_MODE_AF_PP; g.Alternate = GPIO_AF7_USART1; g.Pin = GPIO_PIN_9 | GPIO_PIN_10; HAL_GPIO_Init(GPIOA, &g);
  u1.Instance = USART1; u1.Init.BaudRate = 460800; u1.Init.WordLength = UART_WORDLENGTH_8B;
  u1.Init.StopBits = UART_STOPBITS_1; u1.Init.Mode = UART_MODE_TX_RX; HAL_UART_Init(&u1);
  say("\nmictest\n");
  i2s_init(); HAL_Delay(20);
  static const uint8_t seq[][2] = {
    {0x19, 0x04}, {0x01, 0x50}, {0x02, 0x00}, {0x08, 0x00}, {0x04, 0xC0}, {0x00, 0x12},
    {0x17, 0x18}, {0x18, 0x02}, {0x2B, 0x80},
    {0x03, 0xFF}, {0x09, 0x88}, {0x0A, 0x00}, {0x0B, 0x02}, {0x0C, 0x0C}, {0x0D, 0x02},
    {0x10, 0x00}, {0x11, 0x00}, {0x02, 0xF0}, {0x02, 0x00}, {0x03, 0x00}};
  int ok = 1;
  for (unsigned i = 0; i < sizeof seq / 2; i++) ok &= reg(seq[i][0], seq[i][1]);
  say(ok ? "codec ok\n" : "codec NACK\n");
  int gain = 8;
  for (;;) {
    uint8_t c;
    if (HAL_UART_Receive(&u1, &c, 1, 100) != HAL_OK) continue;
    if (c == 'r') record();
    else if (c == '1') { reg(0x0A, 0x00); say("LIN1/RIN1 (on-board mic)\n"); }
    else if (c == '2') { reg(0x0A, 0x50); say("LIN2/RIN2 (jack mic)\n"); }
    else if (c == 'd') { reg(0x0A, 0xF0); reg(0x0B, 0x02); say("differential L1-R1\n"); }
    else if (c == '+' || c == '-') {
      gain += c == '+' ? 1 : -1; if (gain > 8) gain = 8; if (gain < 0) gain = 0;
      reg(0x09, (uint8_t)(gain << 4 | gain));
      char s[24]; snprintf(s, sizeof s, "gain %d dB\n", gain * 3); say(s);
    }
  }
}
