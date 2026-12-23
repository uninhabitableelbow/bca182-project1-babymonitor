/* stats.c - see stats.h */
#include "stats.h"

#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "bsp.h"
#include "semphr.h"
#include "stm32f4xx.h"
#include "task.h"

typedef struct {
  float v[STATS_RING];
  uint32_t count;
} ring_t;

static ring_t rings[ST_COUNT];
static SemaphoreHandle_t lock;
static float scratch[STATS_RING];

static const char *const names[ST_COUNT] = {"cry_frame", "cry_window", "cry_lag", "audio_wake"};

const char *stats_name(stat_id_t id) { return id < ST_COUNT ? names[id] : "?"; }

void stats_init(void)
{
  if (!lock)
    lock = xSemaphoreCreateMutex();
}

void stats_add(stat_id_t id, float value)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  ring_t *r = &rings[id];
  r->v[r->count % STATS_RING] = value;
  r->count++;
  xSemaphoreGive(lock);
}

static period_t periods[PM_COUNT];
static const uint32_t nominal_us[PM_COUNT] = {32006, 20000, 20000, 1000000, 5000000};   /* audio: 512 / 15997 Hz */

void stats_reset(void)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  for (int i = 0; i < ST_COUNT; i++)
    rings[i].count = 0;
  xSemaphoreGive(lock);
  taskENTER_CRITICAL();
  memset(periods, 0, sizeof periods);
  taskEXIT_CRITICAL();
}

const char *period_name(period_id_t id)
{
  static const char *const n[PM_COUNT] = {"audio", "imu", "alarm", "env", "telemetry"};
  return n[id];
}

void period_mark(period_id_t id, uint32_t latency_us)
{
  uint32_t now = bsp_micros();
  period_t *p = &periods[id];
  taskENTER_CRITICAL();
  if (p->last_us) {
    uint32_t d = now - p->last_us;
    p->sum_us += d;
    p->count++;
    if (d < p->min_us || p->count == 1) p->min_us = d;
    if (d > p->max_us) p->max_us = d;
    if (latency_us > p->worst_latency_us) p->worst_latency_us = latency_us;
    if (latency_us > nominal_us[id] / 2u) p->late++;
  }
  p->last_us = now | 1u;   /* 0 means "not started" */
  taskEXIT_CRITICAL();
}

uint32_t period_tick_latency_us(uint32_t planned_tick)
{
  uint32_t t, in_tick;
  do {   /* a consistent pair of tick count and SysTick position */
    t = xTaskGetTickCount();
    in_tick = (SysTick->LOAD - SysTick->VAL) / (SystemCoreClock / 1000000u);
  } while (t != xTaskGetTickCount());
  return (t - planned_tick) * 1000u + in_tick;
}

void period_get(period_id_t id, period_t *out)
{
  taskENTER_CRITICAL();
  *out = periods[id];
  taskEXIT_CRITICAL();
  out->nominal_us = nominal_us[id];
}

static int cmp(const void *a, const void *b)
{
  float x = *(const float *)a, y = *(const float *)b;
  return (x > y) - (x < y);
}

static void stats_summarise(float *v, uint32_t n, stat_summary_t *out)
{
  memset(out, 0, sizeof *out);
  out->n = n;
  if (n == 0)
    return;
  qsort(v, n, sizeof v[0], cmp);
  double sum = 0;
  for (uint32_t i = 0; i < n; i++)
    sum += v[i];
  out->min = v[0];
  out->max = v[n - 1];
  out->mean = (float)(sum / n);
  out->median = (n % 2) ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
  uint32_t k = (uint32_t)(0.95f * (float)(n - 1) + 0.5f);   /* nearest-rank on 0..n-1 */
  out->p95 = v[k];
}

void stats_summary(stat_id_t id, stat_summary_t *out)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  const ring_t *r = &rings[id];
  uint32_t n = r->count < STATS_RING ? r->count : STATS_RING;
  memcpy(scratch, r->v, n * sizeof(float));
  uint32_t count = r->count;
  xSemaphoreGive(lock);
  stats_summarise(scratch, n, out);   /* sorted outside the lock; only the console task calls this */
  out->count = count;
}
