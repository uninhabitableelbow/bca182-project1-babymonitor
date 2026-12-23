/*
 * task_console.c - serial command line on USART1 (115200 8N1, ST-LINK virtual COM port). Type "help".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "audio_in.h"
#include "bsp.h"
#include "cry_model.h"
#include "rtc_clock.h"
#include "soft_i2c.h"
#include "stats.h"
#include "stm32f4xx_hal.h"
#include "task.h"
#include "task_audio.h"

#define MAX_TASKS 16

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

static void cmd_help(void)
{
  static const char *const lines[] = {
    "status                 alarm state, sensors, faults, network, clock, model",
    "tasks                  FreeRTOS tasks: priority, state, stack high-water mark, CPU %",
    "mem                    flash, RAM, CCM and FreeRTOS heap",
    "stats | stats reset    periods, latency, lost audio blocks, classifier time (median / p95)",
    "audio [s]              level meter for s seconds (default 5), noise floor, microphone check",
    "audio gain <0-24>      microphone gain in dB (not kept after a reset)",
    "sensors on|off         stream of sensor values, one line per second",
    "crywin on|off          print every classifier result",
    "wifi on|off|scan       off = offline test",
    "fault imu|als|aht|mic|flash|hang|none   inject a fault",
    "log [n] | log erase    newest n events / erase the log and the queue",
    "test                   test alarm",
    "ack                    acknowledge",
    "mute [s]               mute for s seconds (default 300), 0 = sound on",
    "show                   status page on the matrix",
    "limits                 alert limits (changed by the backend)",
    "time [YYYY-MM-DD HH:MM:SS]   show / set the clock (UTC)",
    "calib                  the present position becomes tilt 0",
    "i2cscan | keys | lcd on | volume [0-100] | reboot",
#if ENABLE_MICDUMP
    "micdump [s]            TEST BUILD: send s seconds (1-10) of audio over USB (tools/micdump.py)",
#endif
  };
  for (unsigned i = 0; i < sizeof lines / sizeof lines[0]; i++)
    app_log("  %s", lines[i]);
}

static void cmd_status(void)
{
  app_status_t s;
  char t[24];
  const char *alarm;
  int muted;
  alarm_state_t st;
  static const char *const states[] = {"NORMAL", "ALERT", "FAULT"};
  app_status_snapshot(&s);
  app_alarm_info(&alarm, &muted, &st);
  rtc_clock_format(t, sizeof t);
  app_log("Baby monitor %s  up %lu s  boot %lu  last reset: %s", DEVICE_FW_VERSION,
          (unsigned long)(xTaskGetTickCount() / 1000u), (unsigned long)s.boot, app_reset_cause_name());
  app_log("state %s  alarm=%s  muted=%d  faults=0x%02lx  injected=0x%02lx", states[st], alarm, muted,
          (unsigned long)s.faults, (unsigned long)s.inject);
  if (s.cry_valid)
    app_log("cry %s  p=%.3f  windows=%lu", cry_state_name(s.cry), (double)s.cry_p, (unsigned long)s.cry_windows);
  else
    app_log("cry UNKNOWN (no classifier result)");
  app_log("model: %s", CRY_MODEL_NAME);
  app_log("mic %s  level %.1f dBFS  floor %.1f dBFS  L/R corr %.2f", s.mic_ok ? "ok" : "FAULT", (double)s.level.avg_dbfs,
          (double)s.level.floor_dbfs, (double)s.level.lr_corr);
  app_log("AHT %s %.2f C %.1f %%RH | AP3216C %s %.1f lux prox %u | IMU %s tilt %.1f deg moved %d",
          s.aht_valid ? "ok" : "INVALID", (double)s.temp_c, (double)s.rh, s.als_valid ? "ok" : "INVALID", (double)s.lux,
          s.prox, s.imu_ok ? "ok" : "INVALID", (double)s.tilt_deg, s.moved);
  app_log("clock %s UTC (%s, %s)", t, rtc_clock_source(), rtc_clock_was_set() ? "set" : "NOT SET");
  app_log("flash %s  events waiting %lu  lost %lu", s.flash_ok ? "ok" : "FAULT", (unsigned long)s.pending,
          (unsigned long)s.lost_events);
  uint32_t ip = s.net == NET_ONLINE || s.net == NET_WIFI_UP ? s.net_ip : 0;
  app_log("network: %s  ip %lu.%lu.%lu.%lu  rssi %d%s", net_state_name(s.net), (unsigned long)(ip & 255u),
          (unsigned long)(ip >> 8 & 255u), (unsigned long)(ip >> 16 & 255u), (unsigned long)(ip >> 24), s.rssi,
          s.no_backend ? "  BACKEND NOT LISTENING" : "");
  app_log("mqtt: connects %lu  sent %lu  errors %lu  commands %lu  rejected %lu", (unsigned long)s.connects,
          (unsigned long)s.tx_msgs, (unsigned long)s.tx_errors, (unsigned long)s.rx_cmds, (unsigned long)s.rx_bad);
}

static void cmd_tasks(void)
{
  static uint32_t last_total;
  static struct { char name[configMAX_TASK_NAME_LEN]; uint32_t run; } last[MAX_TASKS];
  static TaskStatus_t ts[MAX_TASKS];
  static const char *const states[] = {"run", "ready", "blocked", "susp", "deleted", "?"};
  uint32_t total;
  UBaseType_t n = uxTaskGetSystemState(ts, MAX_TASKS, &total);
  if (n == 0) {
    app_log("more than %d tasks", MAX_TASKS);
    return;
  }
  uint32_t dt = total - last_total;
  app_log("%-12s %4s %-8s %10s %7s", "task", "prio", "state", "stack_free", "cpu%");
  for (UBaseType_t i = 0; i < n; i++) {
    uint32_t prev = 0;
    for (int k = 0; k < MAX_TASKS; k++)
      if (strcmp(last[k].name, ts[i].pcTaskName) == 0)
        prev = last[k].run;
    app_log("%-12s %4lu %-8s %8lu B %6.2f", ts[i].pcTaskName, (unsigned long)ts[i].uxCurrentPriority,
            states[ts[i].eCurrentState < 5 ? ts[i].eCurrentState : 5], (unsigned long)ts[i].usStackHighWaterMark * 4u,
            dt ? (double)(100.0f * (float)(ts[i].ulRunTimeCounter - prev) / (float)dt) : 0.0);
  }
  for (UBaseType_t i = 0; i < n; i++) {
    strncpy(last[i].name, ts[i].pcTaskName, sizeof last[i].name - 1);
    last[i].run = ts[i].ulRunTimeCounter;
  }
  last_total = total;
  app_log("(cpu%% since the previous 'tasks'; the first time: since the start)");
}

static void cmd_mem(void)
{
  uint32_t data = (uint32_t)&_edata - (uint32_t)&_sdata, bss = (uint32_t)&_ebss - (uint32_t)&_sbss;
  uint32_t flash = (uint32_t)&_sidata + data - 0x08000000u;
  app_log("flash %lu B of 1048576", (unsigned long)flash);
  app_log("SRAM .data %lu + .bss %lu = %lu B of 131072 (rest: main stack and newlib heap)", (unsigned long)data,
          (unsigned long)bss, (unsigned long)(data + bss));
  app_log("CCM  FreeRTOS heap %u B: free %u B, minimum ever %u B", (unsigned)configTOTAL_HEAP_SIZE,
          (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());
  app_log("classifier state %lu B", (unsigned long)cry_state_bytes());
}

static void cmd_stats(void)
{
  app_log("%-10s %8s %8s %6s %9s %9s %9s %10s", "period", "nominal", "count", "late", "mean_us", "min_us", "max_us",
          "worst_lat");
  for (int i = 0; i < PM_COUNT; i++) {
    period_t p;
    period_get((period_id_t)i, &p);
    app_log("%-10s %8lu %8lu %6lu %9lu %9lu %9lu %10lu", period_name((period_id_t)i), (unsigned long)p.nominal_us,
            (unsigned long)p.count, (unsigned long)p.late,
            (unsigned long)(p.count ? p.sum_us / p.count : 0u), (unsigned long)p.min_us,
            (unsigned long)p.max_us, (unsigned long)p.worst_latency_us);
  }
  for (int i = 0; i < ST_COUNT; i++) {
    stat_summary_t s;
    stats_summary((stat_id_t)i, &s);
    app_log("%-10s n=%lu of %lu  median %.0f  p95 %.0f  max %.0f us", stats_name((stat_id_t)i), (unsigned long)s.n,
            (unsigned long)s.count, (double)s.median, (double)s.p95, (double)s.max);
  }
  app_status_t st;
  app_status_snapshot(&st);
  app_log("audio buffer: fewest free blocks %lu of %lu (32 ms each)", (unsigned long)st.audio_free_min,
          (unsigned long)audio_pool_blocks());
  app_log("audio blocks %lu  LOST %lu  restarts %lu | read errors: imu %lu (restarts %lu) als %lu aht %lu | log lines dropped %lu",
          (unsigned long)st.audio_blocks, (unsigned long)st.audio_lost, (unsigned long)st.audio_restarts,
          (unsigned long)st.imu_fail, (unsigned long)st.imu_reinit, (unsigned long)st.als_fail,
          (unsigned long)st.aht_fail, (unsigned long)app_log_dropped());
}

static void cmd_audio(int seconds)
{
  if (seconds < 1) seconds = 1;
  if (seconds > 60) seconds = 60;
  for (int i = 0; i < seconds * 4; i++) {
    app_status_t s;
    char bar[41];
    vTaskDelay(pdMS_TO_TICKS(250));
    app_status_snapshot(&s);
    int n = (int)((s.level.avg_dbfs + 80.0f) / 2.0f);
    n = n < 0 ? 0 : n > 40 ? 40 : n;
    memset(bar, '#', (size_t)n);
    bar[n] = '\0';
    app_log("LEVEL %6.1f dBFS (raw %6.1f, floor %6.1f) corr %5.2f clip %lu %s |%s", (double)s.level.avg_dbfs,
            (double)s.level.raw_dbfs, (double)s.level.floor_dbfs, (double)s.level.lr_corr, (unsigned long)s.level.clipped,
            s.mic_ok ? "ok" : "MIC FAULT", bar);
  }
}

static void cmd_i2cscan(void)
{
  static const char *const names[] = {"I2C2 (PF1/PF0)", "I2C3 (PE0/PE1)"};
  for (int b = 0; b < SOFT_I2C_COUNT; b++) {
    char line[80] = "";
    size_t len = 0;
    for (uint8_t a = 0x08; a < 0x78 && len < sizeof line - 4u; a++)
      if (soft_i2c_probe((soft_i2c_bus_t)b, a))
        len += (size_t)snprintf(line + len, sizeof line - len, " %02X", a);
    app_log("%s:%s", names[b], len ? line : " nothing");
  }
  app_log("expected: I2C2 10 (ES8388) 1E (AP3216C) 68 (ICM20608); I2C3 38 (AHT)");
}

static void cmd_time(int argc, char **argv)
{
  unsigned y, mo, d, h, mi, s;
  if (argc >= 3) {
    if (sscanf(argv[1], "%u-%u-%u", &y, &mo, &d) == 3 && sscanf(argv[2], "%u:%u:%u", &h, &mi, &s) == 3) {
      rtc_time_t t = {(uint16_t)y, (uint8_t)mo, (uint8_t)d, (uint8_t)h, (uint8_t)mi, (uint8_t)s};
      if (time_is_valid(&t) && rtc_clock_set_unix(time_to_unix(&t)))
        event_post(EV_CLOCK_SET, 0);
      else
        app_log("not a valid date or time");
    } else {
      app_log("usage: time 2026-12-23 08:30:00   (UTC)");
    }
  }
  char buf[24];
  rtc_clock_format(buf, sizeof buf);
  app_log("clock %s UTC (%s, %s)", buf, rtc_clock_source(), rtc_clock_was_set() ? "set" : "NOT SET");
}

static void cmd_fault(const char *name)
{
  static const struct { const char *name; uint32_t bit; } f[] = {
    {"imu", INJ_IMU}, {"als", INJ_ALS}, {"aht", INJ_AHT}, {"mic", INJ_MIC}, {"flash", INJ_FLASH}, {"hang", INJ_HANG},
    {"none", 0}};
  for (unsigned i = 0; i < sizeof f / sizeof f[0]; i++) {
    if (strcmp(name, f[i].name) != 0)
      continue;
    event_post(EV_FAULT_INJECT, (float)f[i].bit);
    app_lock();
    g_status.inject = f[i].bit;
    app_unlock();
    app_log("injected fault: %s%s", name, f[i].bit == INJ_HANG ? " - the watchdog should reset the board in about 5 s" : "");
    return;
  }
  app_log("fault imu|als|aht|mic|flash|hang|none");
}

static void cmd_limits(void)
{
  limits_t l;
  alarm_get_limits(&l);
  app_log("limits: temp %.1f..%.1f C  rh %.0f..%.0f %%  cry %.2f", (double)l.temp_lo, (double)l.temp_hi, (double)l.rh_lo,
          (double)l.rh_hi, (double)l.cry_thr);
}

static void execute(char *line)
{
  char *argv[5], *save = NULL;
  int argc = 0;
  for (char *tok = strtok_r(line, " \t", &save); tok && argc < 5; tok = strtok_r(NULL, " \t", &save))
    argv[argc++] = tok;
  if (argc == 0)
    return;
  const char *c = argv[0], *a = argc > 1 ? argv[1] : "";
  int on = strcmp(a, "on") == 0;

  if (!strcmp(c, "help") || !strcmp(c, "?")) cmd_help();
  else if (!strcmp(c, "status")) cmd_status();
  else if (!strcmp(c, "tasks")) cmd_tasks();
  else if (!strcmp(c, "mem")) cmd_mem();
  else if (!strcmp(c, "stats")) {
    if (!strcmp(a, "reset")) {
      stats_reset();
      app_lock();
      g_status.audio_free_min = audio_pool_blocks();
      app_unlock();
      app_log("statistics cleared");
    } else {
      cmd_stats();
    }
  } else if (!strcmp(c, "audio")) {
    if (!strcmp(a, "gain")) {
      if (argc > 2)
        app_log("gain: %s", es8388_set_gain(atoi(argv[2])) ? "set" : "FAILED");
      app_log("microphone gain %d dB", es8388_get_gain());
    } else {
      cmd_audio(argc > 1 ? atoi(a) : 5);
    }
  } else if (!strcmp(c, "sensors")) {
    env_stream(on);
  } else if (!strcmp(c, "crywin")) {
    cry_set_verbose(on);
  } else if (!strcmp(c, "wifi")) {
    if (!strcmp(a, "scan")) {
      net_request_scan();
    } else if (on || !strcmp(a, "off")) {
      app_lock();
      g_status.wifi_wanted = (uint8_t)on;
      app_unlock();
      app_log("Wi-Fi %s%s", on ? "on" : "off (offline test)", net_is_configured() ? "" : " - but this build has no network settings");
    } else {
      app_log("wifi on|off|scan");
    }
  } else if (!strcmp(c, "fault")) cmd_fault(a);
  else if (!strcmp(c, "log")) {
    if (!strcmp(a, "erase"))
      app_log("log erase: %s", store_erase_log() ? "done" : "FAILED");
    else
      store_dump(argc > 1 ? atoi(a) : 20);
  } else if (!strcmp(c, "test")) {
    app_alarm_test();
  } else if (!strcmp(c, "ack")) {
    app_log("acknowledged %d alarm(s)", app_alarm_ack(1));
  } else if (!strcmp(c, "mute")) {
    int s = argc > 1 ? atoi(a) : 300;
    s = s < 0 ? 0 : s > 3600 ? 3600 : s;
    app_alarm_mute((uint32_t)s);
    app_log(s ? "muted for %d s" : "sound on (%d)", s);
  } else if (!strcmp(c, "show")) app_show_status();
  else if (!strcmp(c, "limits")) cmd_limits();
  else if (!strcmp(c, "time")) cmd_time(argc, argv);
  else if (!strcmp(c, "calib")) imu_request_reference();
  else if (!strcmp(c, "i2cscan")) cmd_i2cscan();
  else if (!strcmp(c, "keys")) {
    app_log("pressed now: UP %d DOWN %d LEFT %d RIGHT %d", bsp_key_pressed(KEY_UP), bsp_key_pressed(KEY_DOWN),
            bsp_key_pressed(KEY_LEFT), bsp_key_pressed(KEY_RIGHT));
  } else if (!strcmp(c, "lcd") && on) {
    lcd_page_start(1);
  } else if (!strcmp(c, "volume")) {
    if (argc > 1)
      bsp_buzzer_volume(atoi(a));
    app_log("buzzer volume %d %%", bsp_buzzer_get_volume());
#if ENABLE_MICDUMP
  } else if (!strcmp(c, "micdump")) {
    audio_micdump(argc > 1 ? atoi(a) : 3);
#endif
  } else if (!strcmp(c, "reboot")) {
    app_log("rebooting");
    vTaskDelay(pdMS_TO_TICKS(200));
    NVIC_SystemReset();
  } else {
    app_log("unknown command - type help");
  }
}

void task_console(void *arg)
{
  (void)arg;
  vTaskDelay(pdMS_TO_TICKS(1500));   /* after the start-up messages */
  app_log("console ready - type 'help'");
  char line[96];
  size_t len = 0;
  for (;;) {
    char ch;
    if (app_log_read(&ch, 1) != 1)
      continue;
    if (ch == '\r' || ch == '\n') {
      if (len) {
        line[len] = '\0';
        app_log("> %s", line);
        execute(line);
        len = 0;
      }
    } else if ((ch == 0x08 || ch == 0x7F) && len) {
      len--;
    } else if (ch >= 0x20 && ch < 0x7F && len < sizeof line - 1u) {
      line[len++] = ch;
    }
  }
}
