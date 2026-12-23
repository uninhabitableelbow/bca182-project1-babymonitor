/* stats.h - timing evidence measured on the board: distributions (median / p95) and task periods. */
#ifndef STATS_H
#define STATS_H

#include <stdint.h>

typedef enum {
  ST_CRY_FRAME = 0,   /* cry_push() of one 512-sample block without a new result, us */
  ST_CRY_WINDOW,      /* cry_push() that produced a result, us */
  ST_CRY_LAG,         /* DMA interrupt of the newest block -> classifier result, us */
  ST_AUDIO_WAKE,      /* DMA interrupt -> audio task runs, us */
  ST_COUNT
} stat_id_t;

typedef struct {
  uint32_t count;      /* values recorded since the reset of the statistics */
  uint32_t n;          /* values in the summary (last <= STATS_RING) */
  float min, median, p95, max, mean;
} stat_summary_t;

#define STATS_RING 128

void stats_init(void);
void stats_add(stat_id_t id, float value);
void stats_summary(stat_id_t id, stat_summary_t *out);
void stats_reset(void);                    /* distributions and periods */
const char *stats_name(stat_id_t id);

typedef enum { PM_AUDIO = 0, PM_IMU, PM_ALARM, PM_ENV, PM_TELEMETRY, PM_COUNT } period_id_t;
typedef struct {
  uint32_t nominal_us;
  uint32_t count, late;                    /* late = started more than half a period after its planned time */
  uint32_t min_us, max_us;                 /* measured distance between two starts */
  uint32_t worst_latency_us;               /* planned (or interrupt) time -> start */
  uint64_t sum_us;
  uint32_t last_us;
} period_t;

/* Call at the start of every period with the measured lateness. */
void period_mark(period_id_t id, uint32_t latency_us);
/* Lateness of a vTaskDelayUntil() task: `planned` is the updated wake time variable. */
uint32_t period_tick_latency_us(uint32_t planned_tick);
void period_get(period_id_t id, period_t *out);
const char *period_name(period_id_t id);

#endif
