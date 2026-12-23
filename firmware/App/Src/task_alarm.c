/*
 * task_alarm.c - 20 ms loop: keys, alarm rules (Logic/alarm.c), LED matrix, LEDs, buzzer, watchdog feeding.
 *
 * Keys (30 ms debounce):  UP = acknowledge   DOWN = mute 5 min / sound on   RIGHT = test alarm   LEFT = status page
 *
 * Matrix, whole face:  red fast blink = crying        red slow blink = a cry ended, not acknowledged
 *                      amber blink = temperature/humidity     white blink = test alarm
 *                      dim red or dim amber = acknowledged, cause still present
 *                      purple slow blink = device fault       blue slow blink = no connection to the server
 *                      dim green = normal.  Muted: the last LED is white.
 * Status page (6 s):   LEDs 0-9 green = ok, red = bad: AHT, AP3216C, ICM20608, microphone, flash, clock,
 *                      audio without loss, Wi-Fi, server, sound on (not muted).  LEDs 10-18: sound level bar.
 * Red LED: alert (blinks) or fault (on). Blue LED: short flash every 2 s = program alive.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "rtc_clock.h"
#include "semphr.h"
#include "stats.h"
#include "task.h"
#include "ws2812.h"

#define LOOP_MS       20
#define DEBOUNCE_MS   30
#define KEY_MUTE_S    300
#define NET_GRACE_BOOT_MS 45000u   /* joining takes a while: no fault before that */
#define NET_GRACE_MS  5000u
#define OVERRUN_SHOW_MS 10000u

static alarm_t alarm;
static SemaphoreHandle_t alarm_mutex;

typedef enum { FB_NONE = 0, FB_ACK, FB_NOTHING, FB_MUTE, FB_UNMUTE, FB_STATUS, FB_MOVED } feedback_t;
static volatile uint8_t feedback_request;

/* ------------------------------------------------------------------- interface ---- */
static void on_event(void *ctx, ev_type_t type, float value)   /* with the alarm mutex held; does not block */
{
  (void)ctx;
  event_post(type, value);
  if (type == EV_MOVED)
    feedback_request = FB_MOVED;
}

void alarm_module_init(void)
{
  limits_t l;
  limits_defaults(&l);
  alarm_mutex = xSemaphoreCreateMutex();
  alarm_init(&alarm, &l, on_event, NULL);
}

static void lock(void) { xSemaphoreTake(alarm_mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(alarm_mutex); }

void alarm_get_limits(limits_t *out)
{
  lock();
  *out = alarm.lim;
  unlock();
}

void alarm_set_limits(const limits_t *l)
{
  lock();
  alarm.lim = *l;
  unlock();
}

int app_alarm_ack(int local)
{
  lock();
  int n = alarm_ack(&alarm, xTaskGetTickCount());
  unlock();
  if (n && local)
    event_post(EV_ACK_LOCAL, (float)n);
  feedback_request = n ? FB_ACK : FB_NOTHING;
  return n;
}

void app_alarm_mute(uint32_t seconds)
{
  lock();
  alarm_mute(&alarm, seconds, xTaskGetTickCount());
  unlock();
  event_post(EV_MUTE, (float)seconds);
  feedback_request = seconds ? FB_MUTE : FB_UNMUTE;
}

void app_alarm_test(void)
{
  lock();
  alarm_test(&alarm, xTaskGetTickCount());
  unlock();
}

void app_alarm_info(const char **name, int *muted, alarm_state_t *state)
{
  lock();
  if (name) *name = alarm_name(&alarm);
  if (muted) *muted = alarm.muted;
  if (state) *state = alarm_state(&alarm);
  unlock();
}

void app_show_status(void) { feedback_request = FB_STATUS; }

/* ---------------------------------------------------------------------- buzzer ---- */
static const uint16_t PAT_CLICK[] = {15, 0};
static const uint16_t PAT_TWO_CLICKS[] = {15, 100, 15, 0};
static const uint16_t PAT_CRY[] = {200, 100, 200, 100, 200, 0};
static const uint16_t PAT_ENV[] = {150, 120, 150, 0};
static const uint16_t PAT_FAULT[] = {400, 0};
static const uint16_t PAT_TEST[] = {100, 100, 100, 100, 100, 100, 300, 0};
static const uint16_t *pattern;
static int pat_i;
static uint32_t pat_until;

static void beep(const uint16_t *p, uint32_t now)
{
  pattern = p;
  pat_i = 0;
  pat_until = now + p[0];
  bsp_buzzer(1);
}

static void buzzer_service(uint32_t now)
{
  if (!pattern || (int32_t)(now - pat_until) < 0)
    return;
  pat_i++;
  if (pattern[pat_i] == 0) {
    pattern = NULL;
    bsp_buzzer(0);
    return;
  }
  bsp_buzzer(!(pat_i & 1));
  pat_until = now + pattern[pat_i];
}

/* ------------------------------------------------------------------------ keys ---- */
static int key_pressed_event(bsp_key_t k, uint32_t now)   /* 1 once per press */
{
  static struct { uint8_t stable, raw; uint32_t t; } s[KEY_COUNT];
  uint8_t raw = (uint8_t)bsp_key_pressed(k);
  if (raw != s[k].raw) {
    s[k].raw = raw;
    s[k].t = now;
  }
  if (raw == s[k].stable || now - s[k].t < DEBOUNCE_MS)
    return 0;
  s[k].stable = raw;
  return raw;
}

/* ---------------------------------------------------------------------- matrix ---- */
typedef struct { uint8_t r, g, b; } rgb_t;
static rgb_t frame[19], shown[19];

static void face(uint8_t r, uint8_t g, uint8_t b)
{
  for (int i = 0; i < 19; i++)
    frame[i] = (rgb_t){r, g, b};
}

static void draw_status(const app_status_t *s, int muted)
{
  const uint8_t ok[10] = {!(s->faults & FLT_AHT), !(s->faults & FLT_ALS), !(s->faults & FLT_IMU), !(s->faults & FLT_MIC),
                          !(s->faults & FLT_FLASH), !(s->faults & FLT_CLOCK), !(s->faults & FLT_OVERRUN),
                          s->net == NET_WIFI_UP || s->net == NET_ONLINE, s->net == NET_ONLINE, !muted};
  for (int i = 0; i < 10; i++)
    frame[i] = ok[i] ? (rgb_t){0, 12, 0} : (rgb_t){40, 0, 0};
  int bar = (int)((s->level.avg_dbfs + 75.0f) / 6.0f);   /* -75 dBFS: none, -21 dBFS: all nine */
  for (int i = 0; i < 9; i++)
    frame[10 + i] = i < bar ? (rgb_t){0, 0, 30} : (rgb_t){1, 1, 1};
}

static void matrix_send(void)
{
  if (memcmp(frame, shown, sizeof frame) == 0)
    return;
  for (int i = 0; i < 19; i++)
    ws2812_set(i, frame[i].r, frame[i].g, frame[i].b);
  if (ws2812_show())
    memcpy(shown, frame, sizeof shown);
}

static void draw(const app_status_t *s, const alarm_t *a, uint32_t now)
{
  int fast = now / 250u % 2u, slow = now / 1000u % 2u;
  int top = alarm_top(a);
  if (top == AL_CRY && a->item[AL_CRY].phase == AP_ACTIVE)
    face(fast ? 60 : 0, 0, 0);
  else if (top == AL_CRY)
    face(slow ? 30 : 0, 0, 0);
  else if (top == AL_TEST)
    face(fast ? 25 : 0, fast ? 25 : 0, fast ? 25 : 0);
  else if (top >= 0)
    face(fast ? 40 : 0, fast ? 18 : 0, 0);
  else if (a->item[AL_CRY].phase == AP_ACKED)
    face(6, 0, 0);
  else if ((a->faults & FLT_SERIOUS) != 0)
    face(slow ? 25 : 0, 0, slow ? 25 : 0);
  else if (!a->net_ok)
    face(0, 0, slow ? 30 : 0);
  else if (alarm_any_acked(a))
    face(6, 3, 0);
  else
    face(0, 4, 0);
  if (a->muted)
    frame[18] = (rgb_t){15, 15, 15};
  (void)s;
}

/* ------------------------------------------------------------------------ task ---- */
static uint32_t collect_faults(const app_status_t *s, uint32_t now)
{
  uint32_t f = 0;
  if (!s->aht_ok) f |= FLT_AHT;
  if (!s->als_ok) f |= FLT_ALS;
  if (!s->imu_ok) f |= FLT_IMU;
  if (!s->mic_ok) f |= FLT_MIC;
  if (!s->flash_ok) f |= FLT_FLASH;
  if (!rtc_clock_was_set()) f |= FLT_CLOCK;
  if (s->audio_lost && (int32_t)(now - s->audio_lost_tick) < (int32_t)OVERRUN_SHOW_MS) f |= FLT_OVERRUN;
  return f;
}

void task_alarm(void *arg)
{
  (void)arg;
  int matrix = ws2812_init();
  app_lock();
  g_status.matrix_ok = (uint8_t)matrix;
  app_unlock();
  TickType_t next = xTaskGetTickCount();
  uint32_t last_wd = next, net_down_since = 0, fb_until = 0;
  int online_before = 0;
  feedback_t fb = FB_NONE;
  beep(PAT_CLICK, next);

  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(LOOP_MS));
    period_mark(PM_ALARM, period_tick_latency_us(next));
    app_heartbeat(HB_ALARM);
    uint32_t now = xTaskGetTickCount();
    app_status_t s;
    app_status_snapshot(&s);

    /* --- rules --- */
    s.faults = collect_faults(&s, now);
    int online = s.net == NET_ONLINE;
    if (online_before && !online)
      net_down_since = now;
    online_before |= online;
    if (online)
      net_down_since = now;
    uint32_t grace = online_before ? NET_GRACE_MS : NET_GRACE_BOOT_MS;
    alarm_input_t in = {
      .cry_valid = s.cry_valid, .cry = s.cry, .cry_p = s.cry_p,
      .env_valid = s.aht_valid, .temp_c = s.temp_c, .rh = s.rh,
      .lux_valid = s.als_valid, .lux = s.lux,
      .moved = s.imu_ok && s.moved,
      .faults = store_ready() ? s.faults : s.faults & ~FLT_FLASH,
      .net_ok = online || now - net_down_since < grace,
    };
    lock();
    alarm_update(&alarm, &in, now);
    alarm_sound_t snd = alarm_sound(&alarm, now);
    unlock();

    /* --- keys --- */
    if (key_pressed_event(KEY_UP, now)) {
      int n = app_alarm_ack(1);
      app_log("key UP: acknowledged %d alarm(s)", n);
      beep(PAT_CLICK, now);
    }
    if (key_pressed_event(KEY_DOWN, now)) {
      int muted;
      app_alarm_info(NULL, &muted, NULL);
      app_alarm_mute(muted ? 0 : KEY_MUTE_S);
      app_log("key DOWN: sound %s", muted ? "on" : "muted for 5 min");
      beep(muted ? PAT_TWO_CLICKS : PAT_CLICK, now);
    }
    if (key_pressed_event(KEY_RIGHT, now)) {
      app_log("key RIGHT: test alarm");
      app_alarm_test();
    }
    if (key_pressed_event(KEY_LEFT, now)) {
      app_log("key LEFT: status page");
      app_show_status();
      beep(PAT_CLICK, now);
    }

    /* --- outputs --- */
    static const uint16_t *const patterns[] = {NULL, PAT_CRY, PAT_ENV, PAT_FAULT, PAT_TEST};
    if (snd != SND_NONE)
      beep(patterns[snd], now);
    buzzer_service(now);

    if (feedback_request != FB_NONE) {
      fb = (feedback_t)feedback_request;
      feedback_request = FB_NONE;
      fb_until = now + (fb == FB_STATUS ? 6000u : 600u);
    }
    lock();
    alarm_t view = alarm;
    unlock();
    alarm_state_t state = alarm_state(&view);
    if (fb != FB_NONE && (int32_t)(now - fb_until) >= 0)
      fb = FB_NONE;
    if (fb == FB_STATUS && view.item[AL_CRY].phase == AP_ACTIVE)
      fb = FB_NONE;   /* the status page never hides a cry */
    int half = (fb_until - now) / 150u % 2u;
    switch (fb) {
    case FB_STATUS:  draw_status(&s, view.muted); break;
    case FB_ACK:     face(0, half ? 40 : 0, 0); break;
    case FB_NOTHING: face(6, 6, 6); break;
    case FB_MUTE:    face(half ? 20 : 0, half ? 20 : 0, half ? 20 : 0); break;
    case FB_UNMUTE:  face(0, half ? 25 : 0, half ? 25 : 0); break;
    case FB_MOVED:   face(0, 10, 25); break;
    default:         draw(&s, &view, now); break;
    }
    if (matrix)
      matrix_send();
    bsp_led(LED_RED, state == ST_ALERT ? now / 250u % 2u : state == ST_FAULT);
    bsp_led(LED_BLUE, now % 2000u < 60u);

    app_lock();
    g_status.faults = s.faults;
    g_status.muted = view.muted;
    app_unlock();
    if (now - last_wd >= 1000u) {
      last_wd = now;
      app_watchdog_service();
    }
  }
}
