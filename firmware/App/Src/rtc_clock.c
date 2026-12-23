/*
 * rtc_clock.c - STM32 RTC on the LSE crystal (RT-Spark BSP: LSE on PC14/PC15). If the crystal does
 * not start, the RTC runs from the ~32 kHz LSI instead and the diagnostics report it.
 * The backup domain keeps the time (UTC) and copies of the counters across resets (and power loss if a
 * coin cell is fitted).
 */
#include "rtc_clock.h"

#include <stdio.h>

#include "FreeRTOS.h"
#include "stm32f4xx_hal.h"
#include "task.h"

#define BKP_MAGIC      0x5031u   /* "P1": a clock set by the Lab 4 firmware (local time) is not accepted */
#define BKP_FLAG_SET   0x0001u

static RTC_HandleTypeDef hrtc;
static const char *source = "none";
static int ready;

static uint32_t bkp_read(uint32_t reg) { return HAL_RTCEx_BKUPRead(&hrtc, reg); }
static void bkp_write(uint32_t reg, uint32_t v) { HAL_RTCEx_BKUPWrite(&hrtc, reg, v); }

void rtc_clock_init(void)
{
  __HAL_RCC_PWR_CLK_ENABLE();
  HAL_PWR_EnableBkUpAccess();
  hrtc.Instance = RTC;
  hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
  hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
  hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
  hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;

  uint32_t bdcr = RCC->BDCR;
  int running = (bdcr & RCC_BDCR_RTCEN) && (bkp_read(RTC_BKP_DR0) & 0xFFFFu) == BKP_MAGIC;
  if (running) {
    uint32_t sel = bdcr & RCC_BDCR_RTCSEL;
    if (sel == RCC_RTCCLKSOURCE_LSE) {
      source = "LSE";
    } else {
      source = "LSI";
      RCC_OscInitTypeDef osc = {0};   /* LSI is not in the backup domain: restart it */
      osc.OscillatorType = RCC_OSCILLATORTYPE_LSI;
      osc.LSIState = RCC_LSI_ON;
      osc.PLL.PLLState = RCC_PLL_NONE;
      HAL_RCC_OscConfig(&osc);
    }
    __HAL_RTC_WRITEPROTECTION_DISABLE(&hrtc);
    HAL_RTC_WaitForSynchro(&hrtc);
    __HAL_RTC_WRITEPROTECTION_ENABLE(&hrtc);
    hrtc.State = HAL_RTC_STATE_READY;
    ready = 1;
    return;
  }

  /* First start (or backup domain lost): reset it, then try LSE, fall back to LSI. */
  __HAL_RCC_BACKUPRESET_FORCE();
  __HAL_RCC_BACKUPRESET_RELEASE();
  RCC_OscInitTypeDef osc = {0};
  RCC_PeriphCLKInitTypeDef clk = {0};
  osc.OscillatorType = RCC_OSCILLATORTYPE_LSE;
  osc.LSEState = RCC_LSE_ON;
  osc.PLL.PLLState = RCC_PLL_NONE;
  if (HAL_RCC_OscConfig(&osc) == HAL_OK) {
    clk.RTCClockSelection = RCC_RTCCLKSOURCE_LSE;
    hrtc.Init.AsynchPrediv = 127;
    hrtc.Init.SynchPrediv = 255;   /* 32768 / 128 / 256 = 1 Hz */
    source = "LSE";
  } else {
    osc.OscillatorType = RCC_OSCILLATORTYPE_LSI;
    osc.LSEState = RCC_LSE_OFF;
    osc.LSIState = RCC_LSI_ON;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK)
      return;
    clk.RTCClockSelection = RCC_RTCCLKSOURCE_LSI;
    hrtc.Init.AsynchPrediv = 127;
    hrtc.Init.SynchPrediv = 249;   /* ~32000 / 128 / 250 = 1 Hz (LSI is only +-10 %) */
    source = "LSI";
  }
  clk.PeriphClockSelection = RCC_PERIPHCLK_RTC;
  if (HAL_RCCEx_PeriphCLKConfig(&clk) != HAL_OK)
    return;
  __HAL_RCC_RTC_ENABLE();
  if (HAL_RTC_Init(&hrtc) != HAL_OK)
    return;
  ready = 1;
  rtc_time_t t = {2026, 1, 1, 0, 0, 0};
  rtc_clock_set(&t);
  bkp_write(RTC_BKP_DR0, BKP_MAGIC);   /* time-set flag (upper half) cleared */
}

const char *rtc_clock_source(void) { return source; }
int rtc_clock_was_set(void) { return ready && ((bkp_read(RTC_BKP_DR0) >> 16) & BKP_FLAG_SET); }

int rtc_clock_get(rtc_time_t *t)
{
  if (!ready)
    return 0;
  RTC_TimeTypeDef tm;
  RTC_DateTypeDef dt;
  /* Several tasks read the clock: reading TR locks the DR shadow register until DR is read,
   * so the pair must not be interleaved with another task's read (a few register reads). */
  int rtos = xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
  if (rtos)
    taskENTER_CRITICAL();
  HAL_StatusTypeDef a = HAL_RTC_GetTime(&hrtc, &tm, RTC_FORMAT_BIN);
  HAL_StatusTypeDef b = HAL_RTC_GetDate(&hrtc, &dt, RTC_FORMAT_BIN);
  if (rtos)
    taskEXIT_CRITICAL();
  if (a != HAL_OK || b != HAL_OK)
    return 0;
  t->year = (uint16_t)(2000 + dt.Year);
  t->month = dt.Month;
  t->day = dt.Date;
  t->hour = tm.Hours;
  t->minute = tm.Minutes;
  t->second = tm.Seconds;
  return 1;
}

int rtc_clock_set(const rtc_time_t *t)
{
  if (!ready || !time_is_valid(t))
    return 0;
  RTC_TimeTypeDef tm = {0};
  RTC_DateTypeDef dt = {0};
  tm.Hours = t->hour;
  tm.Minutes = t->minute;
  tm.Seconds = t->second;
  tm.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
  tm.StoreOperation = RTC_STOREOPERATION_RESET;
  dt.Year = (uint8_t)(t->year - 2000);
  dt.Month = t->month;
  dt.Date = t->day;
  dt.WeekDay = RTC_WEEKDAY_MONDAY;   /* not used */
  if (HAL_RTC_SetTime(&hrtc, &tm, RTC_FORMAT_BIN) != HAL_OK || HAL_RTC_SetDate(&hrtc, &dt, RTC_FORMAT_BIN) != HAL_OK)
    return 0;
  return 1;
}

uint32_t rtc_clock_unix(void)
{
  rtc_time_t t;
  return rtc_clock_get(&t) ? time_to_unix(&t) : 0;
}

int rtc_clock_set_unix(uint32_t s)
{
  rtc_time_t t;
  time_from_unix(s, &t);
  if (!rtc_clock_set(&t))
    return 0;
  rtc_clock_mark_set();
  return 1;
}

void rtc_clock_format(char *buf, int size)
{
  rtc_time_t t;
  if (!rtc_clock_get(&t)) {
    snprintf(buf, (size_t)size, "----------  --:--:--");
    return;
  }
  snprintf(buf, (size_t)size, "%04u-%02u-%02u %02u:%02u:%02u", t.year, t.month, t.day, t.hour, t.minute, t.second);
}

uint32_t rtc_backup_get(int i) { return ready && i >= 0 && i < RTC_BACKUPS ? bkp_read(RTC_BKP_DR1 + (uint32_t)i) : 0; }

void rtc_backup_set(int i, uint32_t v)
{
  if (ready && i >= 0 && i < RTC_BACKUPS)
    bkp_write(RTC_BKP_DR1 + (uint32_t)i, v);
}

/* Marks the time as set (console or backend). */
void rtc_clock_mark_set(void)
{
  if (ready)
    bkp_write(RTC_BKP_DR0, BKP_MAGIC | ((uint32_t)BKP_FLAG_SET << 16));
}
