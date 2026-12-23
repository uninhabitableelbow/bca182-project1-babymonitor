/*
 * store.c - logger task: event log, offline event queue and settings in the W25Q flash.
 * Flash layout (from the end): 64 sectors event log, before it 2 sectors settings. The rest is not touched.
 * If the flash is missing or fails, new events go to a 32-entry RAM ring (still sent, but lost by a reset),
 * the fault is reported and the flash is tried again every 30 s.
 */
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "queue.h"
#include "rtc_clock.h"
#include "semphr.h"
#include "task.h"
#include "w25q.h"

#define LOG_SECTORS 64u
#define SET_SECTORS 2u
#define RAM_RING    32u
#define RAM_REF     0x80000000u
#define FAIL_LIMIT  3

typedef struct {
  uint8_t type;
  uint32_t evn, uptime_ms;
  float value;
} post_t;

static QueueHandle_t post_q;
static SemaphoreHandle_t mutex;       /* protects everything below */
static flashlog_t flog;
static settings_store_t set_store;
static settings_t settings;
static int mounted, failures;
static logrec_t ram[RAM_RING];
static uint32_t ram_count;
static volatile int ready;
static uint32_t next_evn = 1;
static volatile uint32_t posts_dropped;

static const flash_ops_t w25q_ops = {w25q_read, w25q_write_page, w25q_erase_sector};

void store_init_queue(void)
{
  post_q = xQueueCreate(24, sizeof(post_t));
  mutex = xSemaphoreCreateMutex();
  limits_defaults(&settings.limits);
}

int store_ready(void) { return ready; }

uint32_t event_post(ev_type_t type, float value)
{
  post_t p = {(uint8_t)type, 0, xTaskGetTickCount(), value};
  taskENTER_CRITICAL();
  p.evn = next_evn++;
  taskEXIT_CRITICAL();
  if (xQueueSend(post_q, &p, 0) == pdTRUE)
    return p.evn;
  posts_dropped++;
  return 0;
}

static void lock(void) { xSemaphoreTake(mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(mutex); }

static int injected(void)
{
  app_lock();
  int f = (g_status.inject & INJ_FLASH) != 0;
  app_unlock();
  return f;
}

static int usable(void) { return mounted && !injected(); }

static uint32_t ram_pending(void)
{
  uint32_t n = 0;
  for (uint32_t i = 0; i < RAM_RING; i++)
    n += ram[i].magic != 0 && ram[i].sent == 0xFF;
  return n;
}

static void publish_status(void)   /* with the lock held */
{
  uint32_t pending = (mounted ? flog.pending : 0) + ram_pending();
  int ok = usable();
  app_lock();
  g_status.flash_ok = (uint8_t)ok;
  g_status.pending = pending;
  g_status.lost_events = flog.lost + posts_dropped;
  g_status.boot = settings.boot;
  app_unlock();
}

static void note_failure(void)
{
  if (++failures >= FAIL_LIMIT && mounted) {
    mounted = 0;
    app_log("flash: %d failures in a row, events are kept in RAM", failures);
  }
}

static int mount(settings_t *loaded)
{
  uint32_t size = w25q_init() ? w25q_size() : 0;
  if (size < 4u * (LOG_SECTORS + SET_SECTORS) * FLASH_SECTOR)
    return 0;
  uint32_t log_start = size - LOG_SECTORS * FLASH_SECTOR;
  if (!settings_load(&set_store, &w25q_ops, log_start - SET_SECTORS * FLASH_SECTOR, loaded))
    return 0;
  if (!flashlog_mount(&flog, &w25q_ops, log_start, LOG_SECTORS))
    return 0;
  mounted = 1;
  failures = 0;
  return 1;
}

static int save_settings(void)
{
  rtc_backup_set(0, settings.boot);
  rtc_backup_set(1, (uint32_t)settings.last_n);
  rtc_backup_set(2, (uint32_t)(settings.last_n >> 32));
  if (!usable())
    return 0;
  int ok = settings_save(&set_store, &settings);
  if (!ok)
    note_failure();
  return ok;
}

void store_get(settings_t *out)
{
  lock();
  *out = settings;
  unlock();
}

int store_save_command(uint64_t n, const char *cid)
{
  lock();
  settings.last_n = n;
  strncpy(settings.last_cid, cid, sizeof settings.last_cid - 1);   /* static storage: stays terminated */
  int ok = save_settings();
  unlock();
  return ok;
}

int store_save_limits(const limits_t *l)
{
  lock();
  settings.limits = *l;
  int ok = save_settings();
  unlock();
  return ok;
}

int store_next_event(logrec_t *r, uint32_t *ref)
{
  int found = 0;
  lock();
  if (usable())
    found = flashlog_next_pending(&flog, r, ref);
  for (uint32_t k = RAM_RING; !found && k > 0; k--) {   /* oldest first */
    uint32_t i = (ram_count + RAM_RING - k) % RAM_RING;
    if (ram[i].magic != 0 && ram[i].sent == 0xFF) {
      *r = ram[i];
      *ref = RAM_REF | i;
      found = 1;
    }
  }
  unlock();
  return found;
}

void store_mark_sent(uint32_t ref)
{
  lock();
  if (ref & RAM_REF)
    ram[(ref & ~RAM_REF) % RAM_RING].sent = 0x00;
  else if (usable() && !flashlog_mark_sent(&flog, ref))
    note_failure();
  publish_status();
  unlock();
}

static void store_event(const post_t *p)
{
  logrec_t r;
  memset(&r, 0, sizeof r);
  r.type = p->type;
  r.uptime_ms = p->uptime_ms;
  r.boot = settings.boot;
  r.evn = p->evn;
  r.value = p->value;
  r.clock_set = (uint8_t)rtc_clock_was_set();
  uint32_t waited_s = (xTaskGetTickCount() - p->uptime_ms) / 1000u;
  uint32_t now = rtc_clock_unix();
  r.unix_s = r.clock_set && now > waited_s ? now - waited_s : 0;
  lock();
  int ok = usable() && flashlog_append(&flog, &r, ev_is_remote(p->type));
  if (ok) {
    failures = 0;
  } else {
    if (usable())
      note_failure();
    logrec_finish(&r, 0, ev_is_remote(p->type));
    ram[ram_count++ % RAM_RING] = r;
  }
  publish_status();
  unlock();
}

static void print_record(const logrec_t *r)
{
  char when[32] = "clock not set";
  if (r->clock_set) {
    rtc_time_t t;
    time_from_unix(r->unix_s, &t);
    snprintf(when, sizeof when, "%04u-%02u-%02u %02u:%02u:%02uZ", t.year, t.month, t.day, t.hour, t.minute, t.second);
  }
  app_log("  %lu-%lu %-12s value=%.2f %s up=%lus %s", (unsigned long)r->boot, (unsigned long)r->evn, ev_name(r->type),
          (double)r->value, when, (unsigned long)(r->uptime_ms / 1000u),
          !ev_is_remote(r->type) ? "local" : r->sent == 0xFF ? "PENDING" : "sent");
}

void store_dump(int n)
{
  logrec_t r;
  int shown = 0;
  for (int i = 0; i < n; i++, shown++) {
    lock();
    int ok = usable() && flashlog_get_back(&flog, (uint32_t)i, &r);
    unlock();
    if (!ok)
      break;
    print_record(&r);
  }
  lock();
  uint32_t head = mounted ? flog.head : 0, pending = mounted ? flog.pending : 0, cap = mounted ? flashlog_capacity(&flog) : 0;
  int ok = usable();
  unlock();
  app_log("flash log: %s, %d shown (newest first), %lu pending, slot %lu of %lu", ok ? "ok" : "NOT AVAILABLE", shown,
          (unsigned long)pending, (unsigned long)head, (unsigned long)cap);
  for (uint32_t i = 0; i < RAM_RING && i < ram_count; i++) {
    lock();
    r = ram[(ram_count - 1u - i) % RAM_RING];
    unlock();
    print_record(&r);
  }
  if (ram_count)
    app_log("(%lu events went to the RAM ring since the start)", (unsigned long)ram_count);
}

int store_erase_log(void)
{
  lock();
  int ok = usable() && flashlog_erase_all(&flog);
  memset(ram, 0, sizeof ram);
  ram_count = 0;
  publish_status();
  unlock();
  return ok;
}

void task_logger(void *arg)
{
  (void)arg;
  lock();
  int ok = !injected() && mount(&settings);
  uint32_t boot2 = rtc_backup_get(0);
  uint64_t n2 = rtc_backup_get(1) | (uint64_t)rtc_backup_get(2) << 32;
  if (boot2 > settings.boot) settings.boot = boot2;
  if (n2 > settings.last_n) {
    settings.last_n = n2;
    settings.last_cid[0] = '\0';
  }
  settings.boot++;
  int saved = save_settings();
  limits_t lim = settings.limits;
  publish_status();
  unlock();
  alarm_set_limits(&lim);
  app_log("flash: JEDEC %06lX, %lu KB, %s; boot %lu%s, %lu events waiting", (unsigned long)w25q_jedec_id(),
          (unsigned long)(w25q_size() / 1024u), ok ? "log mounted" : "NOT AVAILABLE", (unsigned long)settings.boot,
          saved ? "" : " (boot number NOT saved in flash)", (unsigned long)(ok ? flog.pending : 0));
  event_post(EV_BOOT, (float)app_reset_cause());
  ready = 1;

  TickType_t last_try = xTaskGetTickCount();
  for (;;) {
    post_t p;
    if (xQueueReceive(post_q, &p, pdMS_TO_TICKS(1000)) == pdTRUE) {
      const char *tag = p.type == EV_CRY_START ? "CRYEVT" : p.type == EV_TEST ? "TESTEVT" : "EVT";
      app_log("%s id=%lu-%lu t_ms=%lu type=%s value=%.2f", tag, (unsigned long)settings.boot, (unsigned long)p.evn,
              (unsigned long)p.uptime_ms, ev_name(p.type), (double)p.value);
      store_event(&p);
      continue;
    }
    lock();
    if (!mounted && !injected() && xTaskGetTickCount() - last_try > pdMS_TO_TICKS(30000)) {
      last_try = xTaskGetTickCount();
      settings_t ignored = settings;   /* the values in RAM are newer than those in flash */
      if (mount(&ignored)) {
        app_log("flash: available again");
        save_settings();
      }
    }
    publish_status();                  /* also follows "fault flash" within a second */
    unlock();
  }
}
