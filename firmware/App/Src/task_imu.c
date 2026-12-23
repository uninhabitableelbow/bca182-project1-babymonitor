/*
 * task_imu.c - ICM20608 at 50 Hz (vTaskDelayUntil): tilt and movement of the device, nothing else.
 * Failed reads are counted and never used as data; after 0.5 s of failures the bus and sensor are re-started.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "icm20608.h"
#include "motion.h"
#include "soft_i2c.h"
#include "stats.h"
#include "task.h"

#define PERIOD_MS    20
#define FAIL_LIMIT   25     /* 0.5 s */
#define RETRY_EVERY  250    /* then try a restart every 5 s */

static volatile int new_reference;
void imu_request_reference(void) { new_reference = 1; }

static int imu_start(void)
{
  uint8_t who = 0;
  if (!icm20608_init(&who))
    return 0;
  icm20608_calibrate_gyro(25);
  app_log("ICM20608 at 0x%02X, WHO_AM_I 0x%02X", icm20608_address(), who);
  return 1;
}

void task_imu(void *arg)
{
  (void)arg;
  motion_t motion;
  imu_sample_t s;
  uint32_t fails = 0;
  motion_init(&motion);
  int present = imu_start();
  if (!present)
    app_log("ICM20608 not found on soft I2C2: sensor fault, retrying");
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    if ((TickType_t)(xTaskGetTickCount() - next) >= pdMS_TO_TICKS(5 * PERIOD_MS))
      next = xTaskGetTickCount();   /* after a sensor restart: do not run a burst of missed periods */
    vTaskDelayUntil(&next, pdMS_TO_TICKS(PERIOD_MS));
    period_mark(PM_IMU, period_tick_latency_us(next));
    app_heartbeat(HB_IMU);

    app_lock();
    int inject = (g_status.inject & INJ_IMU) != 0;
    app_unlock();
    int ok = present && !inject && icm20608_read(&s, NULL);
    if (ok) {
      icm20608_track_bias(&s);
      const float a[3] = {s.ax, s.ay, s.az}, g[3] = {s.gx, s.gy, s.gz};
      motion_update(&motion, a, g);
      if (new_reference) {
        new_reference = 0;
        motion_set_reference(&motion);
      }
      fails = 0;
    } else {
      fails++;
      if (!inject && fails >= FAIL_LIMIT && (fails - FAIL_LIMIT) % RETRY_EVERY == 0) {
        soft_i2c_recover(SOFT_I2C2);
        present = imu_start();
        app_lock();
        g_status.imu_reinit++;
        app_unlock();
      }
    }
    app_lock();
    g_status.imu_ok = fails < FAIL_LIMIT && (ok || g_status.imu_ok);
    if (ok) {
      g_status.moved = motion.moved;
      g_status.tilt_deg = motion.tilt_deg;
      g_status.acc[0] = s.ax;
      g_status.acc[1] = s.ay;
      g_status.acc[2] = s.az;
    } else {
      g_status.imu_fail++;
    }
    app_unlock();
  }
}
