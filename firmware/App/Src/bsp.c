/* bsp.c - LEDs, buzzer, keys, 1 MHz time base (TIM2) and the DWT cycle counter. */
#include "bsp.h"

#include "board_pins.h"

static uint32_t timebase_ready;

void bsp_timebase_us_init(void)
{
  if (timebase_ready)
    return;
  __HAL_RCC_TIM2_CLK_ENABLE();
  /* TIM2 is on APB1: 42 MHz bus, timer clock x2 = 84 MHz -> prescaler 84 gives 1 MHz. */
  TIM2->CR1 = 0;
  TIM2->PSC = 84 - 1;
  TIM2->ARR = 0xFFFFFFFFu;
  TIM2->CNT = 0;
  TIM2->EGR = TIM_EGR_UG;
  TIM2->CR1 = TIM_CR1_CEN;
  timebase_ready = 1;
}

uint32_t bsp_micros(void) { return TIM2->CNT; }

void bsp_cycles_init(void)
{
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

uint32_t bsp_cycles(void) { return DWT->CYCCNT; }

void bsp_delay_us(uint32_t us)
{
  uint32_t start = bsp_micros();
  while ((uint32_t)(bsp_micros() - start) < us) {
  }
}

/* Buzzer: PB0 is TIM8_CH2N (AF3). The buzzer is an active one (it beeps on a DC level), so its
 * loudness is set by switching it with a 20 kHz PWM: the duty cycle lowers the average drive. */
#define BEEP_PWM_ARR (168000000u / 20000u - 1u)   /* TIM8 on APB2: 168 MHz timer clock -> 20 kHz */
static uint8_t beep_volume = BEEP_DEFAULT_VOLUME;
static int beep_on;

static void buzzer_pwm_init(void)
{
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_TIM8_CLK_ENABLE();
  TIM8->CR1 = 0;
  TIM8->PSC = 0;
  TIM8->ARR = BEEP_PWM_ARR;
  TIM8->CCR2 = 0;                                          /* silent */
  TIM8->CCMR1 = (6u << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE;  /* PWM mode 1 */
  TIM8->CCER = TIM_CCER_CC2NE;                             /* only the N output, not inverted */
  TIM8->BDTR = TIM_BDTR_MOE;
  TIM8->EGR = TIM_EGR_UG;
  TIM8->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
  g.Pin = BEEP_PIN;
  g.Mode = GPIO_MODE_AF_PP;
  g.Pull = GPIO_PULLDOWN;
  g.Speed = GPIO_SPEED_FREQ_LOW;
  g.Alternate = GPIO_AF3_TIM8;
  HAL_GPIO_Init(BEEP_PORT, &g);
}

static void buzzer_apply(void)
{
  TIM8->CCR2 = beep_on ? (BEEP_PWM_ARR + 1u) * beep_volume / 100u : 0u;
}

void bsp_buzzer_volume(int percent)
{
  beep_volume = (uint8_t)(percent < 0 ? 0 : percent > 100 ? 100 : percent);
  buzzer_apply();
}

int bsp_buzzer_get_volume(void) { return beep_volume; }

static void out_pin(GPIO_TypeDef *port, uint16_t pin, GPIO_PinState initial)
{
  GPIO_InitTypeDef g = {0};
  HAL_GPIO_WritePin(port, pin, initial);
  g.Pin = pin;
  g.Mode = GPIO_MODE_OUTPUT_PP;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(port, &g);
}

static void in_pin(GPIO_TypeDef *port, uint16_t pin)
{
  GPIO_InitTypeDef g = {0};
  g.Pin = pin;
  g.Mode = GPIO_MODE_INPUT;
  g.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(port, &g);
}

void bsp_init(void)
{
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE();

  out_pin(LED_R_PORT, LED_R_PIN, GPIO_PIN_SET);       /* off (active low) */
  out_pin(LED_B_PORT, LED_B_PIN, GPIO_PIN_SET);
  buzzer_pwm_init();                                  /* silent until bsp_buzzer(1) */
  in_pin(KEY_UP_PORT, KEY_UP_PIN);
  in_pin(KEY_DOWN_PORT, KEY_DOWN_PIN);
  in_pin(KEY_LEFT_PORT, KEY_LEFT_PIN);
  in_pin(KEY_RIGHT_PORT, KEY_RIGHT_PIN);

  bsp_timebase_us_init();
  bsp_cycles_init();
}

void bsp_led(bsp_led_t led, int on)
{
  GPIO_PinState s = on ? GPIO_PIN_RESET : GPIO_PIN_SET;
  if (led == LED_RED)
    HAL_GPIO_WritePin(LED_R_PORT, LED_R_PIN, s);
  else
    HAL_GPIO_WritePin(LED_B_PORT, LED_B_PIN, s);
}

void bsp_buzzer(int on)
{
  beep_on = on;
  buzzer_apply();
}

int bsp_key_pressed(bsp_key_t key)
{
  switch (key) {
  case KEY_UP:    return HAL_GPIO_ReadPin(KEY_UP_PORT, KEY_UP_PIN) == GPIO_PIN_RESET;
  case KEY_DOWN:  return HAL_GPIO_ReadPin(KEY_DOWN_PORT, KEY_DOWN_PIN) == GPIO_PIN_RESET;
  case KEY_LEFT:  return HAL_GPIO_ReadPin(KEY_LEFT_PORT, KEY_LEFT_PIN) == GPIO_PIN_RESET;
  case KEY_RIGHT: return HAL_GPIO_ReadPin(KEY_RIGHT_PORT, KEY_RIGHT_PIN) == GPIO_PIN_RESET;
  default:        return 0;
  }
}

const char *bsp_key_name(bsp_key_t key)
{
  static const char *const names[KEY_COUNT] = {"UP", "DOWN", "LEFT", "RIGHT"};
  return key < KEY_COUNT ? names[key] : "?";
}
