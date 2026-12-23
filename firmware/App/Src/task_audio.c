/*
 * task_audio.c - audio acquisition (audio task) and the cry classifier (cry task).
 *
 *   DMA half/full interrupt -> notification -> audio task: (L - R) / 2, level meter, microphone check
 *     -> pool block -> cry queue -> cry task: cry_push(), confirmation -> shared status -> alarm task
 *
 * 34 pool blocks = 1.09 s: the classifier may be late by 1 s before a block is lost. Lost blocks are
 * counted and reported (fault bit 6). Samples are overwritten in RAM and never stored or sent.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "audio_in.h"
#include "bsp.h"
#include "cry_model.h"
#include "queue.h"
#include "stats.h"
#include "task.h"
#include "task_audio.h"

#define POOL_CCM 11u       /* only the CPU touches the pool, so a part fits into the CCM RAM */
#define POOL_RAM 23u
#define POOL (POOL_CCM + POOL_RAM)
#define FLAT_LIMIT 62u     /* 2 s without any change: stuck data */
#define ODD_LIMIT  312u    /* 10 s without the microphone's inverted channels */

_Static_assert(sizeof(cry_state_t) <= 24u * 1024u, "contract: classifier state + scratch <= 24 KB");

typedef struct {
  uint32_t t_us;           /* interrupt time of the block */
  uint8_t index;
} block_msg_t;

static int16_t pool_ccm[POOL_CCM][AUDIO_BLOCK] __attribute__((section(".ccmbss")));
static int16_t pool_ram[POOL_RAM][AUDIO_BLOCK];
static int16_t *block(uint8_t i) { return i < POOL_CCM ? pool_ccm[i] : pool_ram[i - POOL_CCM]; }
static QueueHandle_t free_q, full_q;
static cry_state_t cry_state;
static volatile int verbose;

const char *cry_state_name(int s) { return s == 2 ? "crying" : s == 1 ? "possible" : "none"; }
void cry_set_verbose(int on) { verbose = on; }
uint32_t audio_pool_blocks(void) { return POOL; }
uint32_t cry_state_bytes(void) { return sizeof cry_state; }

#if ENABLE_MICDUMP
static StreamBufferHandle_t dump_stream;
static volatile uint32_t dump_lost;
#endif

void audio_init_queues(void)
{
  free_q = xQueueCreate(POOL, sizeof(uint8_t));
  full_q = xQueueCreate(POOL, sizeof(block_msg_t));
  g_status.audio_free_min = POOL;
  for (uint8_t i = 0; i < POOL; i++)
    xQueueSend(free_q, &i, 0);
}

static void count_lost(uint32_t n)
{
  app_lock();
  g_status.audio_lost += n;
  g_status.audio_lost_tick = xTaskGetTickCount();
  app_unlock();
}

void task_audio(void *arg)
{
  (void)arg;
  static audio_level_t level;
  audio_level_init(&level);
  audio_in_start(xTaskGetCurrentTaskHandle());
  uint32_t errors = audio_in_dma_errors();
  for (;;) {
    uint32_t n = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
    app_heartbeat(HB_AUDIO);
    if (n == 0 || audio_in_dma_errors() != errors) {   /* no clock, or a slip that could swap the channels */
      audio_in_start(xTaskGetCurrentTaskHandle());
      errors = audio_in_dma_errors();
      ulTaskNotifyTake(pdTRUE, 0);
      app_lock();
      g_status.audio_restarts++;
      if (n == 0)
        g_status.mic_ok = 0;
      app_unlock();
      continue;
    }
    uint32_t t_us;
    const int16_t *stereo = audio_in_block(&t_us);
    uint32_t wake_us = bsp_micros() - t_us;
    period_mark(PM_AUDIO, wake_us);
    stats_add(ST_AUDIO_WAKE, (float)wake_us);
    if (n > 1)
      count_lost(n - 1);

    app_lock();
    uint32_t inject = g_status.inject;
    app_unlock();
    static const int16_t silence[AUDIO_BLOCK * 2] __attribute__((section(".rodata"))) = {0};  /* injected "dead microphone" */
    if (inject & INJ_MIC)
      stereo = silence;

    block_msg_t m = {t_us, 0};
    if (xQueueReceive(free_q, &m.index, 0) != pdTRUE) {
      count_lost(1);
      continue;
    }
    audio_level_block(&level, stereo, block(m.index), AUDIO_BLOCK);
#if ENABLE_MICDUMP
    if (dump_stream && xStreamBufferSend(dump_stream, block(m.index), AUDIO_BLOCK * 2u, 0) != AUDIO_BLOCK * 2u)
      dump_lost++;
#endif
    uint32_t left = uxQueueMessagesWaiting(free_q);
    xQueueSend(full_q, &m, 0);   /* cannot fail: as many places as blocks */

    app_lock();
    g_status.audio_blocks++;
    if (left < g_status.audio_free_min)
      g_status.audio_free_min = left;
    g_status.level = level;
    g_status.mic_ok = g_status.codec_ok && level.flat_blocks < FLAT_LIMIT && level.odd_blocks < ODD_LIMIT;
    app_unlock();
  }
}

void task_cry(void *arg)
{
  (void)arg;
  cry_confirm_t confirm;
  cry_result_t res;
  int was_ok = 0;
  cry_init(&cry_state);
  cry_confirm_init(&confirm);
  app_log("cry classifier: %s, state %lu B", CRY_MODEL_NAME, (unsigned long)sizeof cry_state);
  for (;;) {
    block_msg_t m;
    app_lock();
    uint32_t inject = g_status.inject;
    int mic_ok = g_status.mic_ok;
    app_unlock();
    if (inject & INJ_HANG) {     /* simulated software hang: no heartbeat, the watchdog must reset the board */
      for (;;)
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    app_heartbeat(HB_CRY);
    if (xQueueReceive(full_q, &m, pdMS_TO_TICKS(500)) != pdTRUE)
      continue;
    if (!mic_ok) {               /* no result is better than a result from a dead microphone */
      xQueueSend(free_q, &m.index, 0);
      if (was_ok) {
        app_lock();
        g_status.cry_valid = 0;
        g_status.cry = 0;
        app_unlock();
      }
      was_ok = 0;
      continue;
    }
    if (!was_ok) {
      was_ok = 1;
      cry_init(&cry_state);
      cry_confirm_init(&confirm);
    }
    uint32_t c0 = bsp_cycles();
    int ready = cry_push(&cry_state, block(m.index), AUDIO_BLOCK, &res);
    float us = (float)(bsp_cycles() - c0) / BSP_CYCLES_PER_US;   /* includes preemption by higher tasks */
    xQueueSend(free_q, &m.index, 0);
    stats_add(ready ? ST_CRY_WINDOW : ST_CRY_FRAME, us);
    if (!ready)
      continue;
    limits_t lim;
    alarm_get_limits(&lim);
    int state = cry_confirm_update(&confirm, cry_apply_threshold(res.p_cry, lim.cry_thr, CRY_MODEL_THRESHOLD));
    stats_add(ST_CRY_LAG, (float)(bsp_micros() - m.t_us));
    app_lock();
    g_status.cry_valid = 1;
    g_status.cry = (uint8_t)state;
    g_status.cry_p = res.p_cry;
    g_status.cry_windows++;
    app_unlock();
    if (verbose)
      app_log("CRYWIN n=%lu p=%.3f state=%s level=%.1f", (unsigned long)res.window, (double)res.p_cry,
              cry_state_name(state), (double)res.level_dbfs);
  }
}

#if ENABLE_MICDUMP
/* Sends `seconds` of mono audio live over USB for verification: text line, raw little-endian int16, text line. */
void audio_micdump(int seconds)
{
  static uint8_t storage[8 * 1024 + 1];
  static StaticStreamBuffer_t control;
  static uint8_t chunk[512];
  if (seconds < 1) seconds = 1;
  if (seconds > 10) seconds = 10;
  uint32_t total = (uint32_t)seconds * AUDIO_FS / AUDIO_BLOCK * AUDIO_BLOCK * 2u, sent = 0;
  StreamBufferHandle_t sb = xStreamBufferCreateStatic(sizeof storage - 1, 1, storage, &control);
  app_log("MICDUMP bytes=%lu rate=%u baud=%u", (unsigned long)total, AUDIO_FS, MICDUMP_BAUD);
  app_log_raw_mode(1, MICDUMP_BAUD);
  vTaskDelay(pdMS_TO_TICKS(500));   /* time for the PC to change its baud rate */
  dump_lost = 0;
  dump_stream = sb;
  while (sent < total) {
    size_t n = xStreamBufferReceive(sb, chunk, sizeof chunk, pdMS_TO_TICKS(1000));
    if (n == 0)
      break;
    if (n > total - sent)
      n = total - sent;
    app_log_raw_write(chunk, n);
    sent += (uint32_t)n;
  }
  dump_stream = NULL;
  vTaskDelay(pdMS_TO_TICKS(500));
  app_log_raw_mode(0, 115200);
  memset(storage, 0, sizeof storage);
  memset(chunk, 0, sizeof chunk);
  app_log("MICDUMP done sent=%lu lost_blocks=%lu", (unsigned long)sent, (unsigned long)dump_lost);
}
#endif
