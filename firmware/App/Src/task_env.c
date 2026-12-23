/*
 * task_env.c - slow sensors: AP3216C every 1 s, AHT10/AHT2x every 2 s (the measurement itself takes 80 ms).
 * Also sets up the ES8388 codec, because it sits on the same slow I2C bus and the audio task must not wait for it.
 */
#include "FreeRTOS.h"
#include "aht10.h"
#include "ap3216c.h"
#include "app.h"
#include "app_log.h"
#include "audio_in.h"
#include "rtc_clock.h"
#include "stats.h"
#include "task.h"

static volatile int stream;
void env_stream(int on) { stream = on; }

static void codec_service(uint32_t tick)
{
  static uint32_t bad;
  app_lock();
  int codec = g_status.codec_ok, mic = g_status.mic_ok, inject = (g_status.inject & INJ_MIC) != 0;
  app_unlock();
  bad = codec && mic ? 0 : bad + 1;
  if (inject || (tick != 0 && bad % 15 != 0) || (codec && mic))
    return;   /* set up once, then again after every 15 s of failure */
  int ok = es8388_init();
  app_log("ES8388 codec: %s (microphone gain %d dB)", ok ? "configured" : "NO ANSWER on soft I2C2", es8388_get_gain());
  app_lock();
  g_status.codec_ok = (uint8_t)ok;
  app_unlock();
}

void task_env(void *arg)
{
  (void)arg;
  char t[24];
  rtc_clock_format(t, sizeof t);
  app_log("RTC (%s): %s UTC%s", rtc_clock_source(), t, rtc_clock_was_set() ? "" : " - clock NOT set");
  vTaskDelay(pdMS_TO_TICKS(50));   /* the codec needs the running master clock */
  codec_service(0);
  int als = ap3216c_init();
  app_log("AP3216C: %s", als ? "ready" : "NOT FOUND");
  int aht = aht10_init();
  app_log("AHT10/AHT2x: %s", aht ? aht10_variant() : "NOT FOUND");
  lcd_page_start(0);

  uint32_t tick = 0, als_fail = 0, aht_fail = 0;
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(1000));
    period_mark(PM_ENV, period_tick_latency_us(next));
    tick++;
    codec_service(tick);
    app_lock();
    uint32_t inject = g_status.inject;
    app_unlock();

    ap3216c_reading_t r;
    int ok = als && !(inject & INJ_ALS) && ap3216c_read(&r);
    als_fail = ok ? 0 : als_fail + 1;
    if (als_fail && als_fail % 10 == 0 && !(inject & INJ_ALS))
      als = ap3216c_init();
    app_lock();
    g_status.als_ok = als_fail < 3;
    g_status.als_valid = (uint8_t)ok;
    if (ok) {
      g_status.lux = r.lux;
      g_status.ps_valid = r.ps_valid;
      if (r.ps_valid)
        g_status.prox = r.ps;
    } else {
      g_status.als_fail++;
    }
    app_unlock();

    if (tick % 2 == 0) {
      float temp = 0, rh = 0;
      ok = aht && !(inject & INJ_AHT) && aht10_measure(&temp, &rh) && temp > -40.0f && temp < 85.0f && rh <= 100.0f;
      aht_fail = ok ? 0 : aht_fail + 1;
      if (aht_fail && aht_fail % 10 == 0 && !(inject & INJ_AHT))
        aht = aht10_init();
      app_lock();
      g_status.aht_ok = aht_fail < 2;
      g_status.aht_valid = (uint8_t)ok;
      if (ok) {
        g_status.temp_c = temp;
        g_status.rh = rh;
      } else {
        g_status.aht_fail++;
      }
      app_unlock();
    }

    if (stream) {
      app_status_t s;
      app_status_snapshot(&s);
      rtc_clock_format(t, sizeof t);
      app_log("SENS utc=%s set=%d temp=%.2f%s rh=%.1f%s lux=%.1f%s prox=%u%s tilt=%.1f moved=%d%s", t, rtc_clock_was_set(),
              (double)s.temp_c, s.aht_valid ? "" : "(INVALID)", (double)s.rh, s.aht_valid ? "" : "(INVALID)",
              (double)s.lux, s.als_valid ? "" : "(INVALID)", s.prox, s.als_valid && s.ps_valid ? "" : "(INVALID)",
              (double)s.tilt_deg, s.moved, s.imu_ok ? "" : "(INVALID)");
    }
    lcd_page_update();
  }
}
