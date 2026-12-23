/* alarm.c - see alarm.h. Times are uint32_t milliseconds; differences are safe across the wrap. */
#include "alarm.h"

#include <string.h>

#define CRY_END_MS     10000u
#define CRY_REALARM_MS 120000u
#define ENV_HOLD_MS    10000u
#define TEMP_HYST      0.5f
#define RH_HYST        2.0f
#define LUX_DARK       5.0f
#define LUX_LIGHT      15.0f
#define LUX_HOLD_MS    10000u
#define REST_MS        5000u
#define FAULT_ON_MS    2000u
#define FAULT_OFF_MS   5000u
#define TEST_MS        5000u

static void emit(alarm_t *a, ev_type_t t, float v)
{
  if (a->emit)
    a->emit(a->ctx, t, v);
}

void alarm_init(alarm_t *a, const limits_t *lim, alarm_emit_t emit_fn, void *ctx)
{
  memset(a, 0, sizeof *a);
  a->lim = *lim;
  a->dark = -1;
  a->moved_armed = 1;
  a->net_ok = 1;
  a->emit = emit_fn;
  a->ctx = ctx;
}

/* Returns 1 once `cond` has been true without a break for hold_ms. */
static int held(uint8_t *timing, uint32_t *t0, int cond, uint32_t hold_ms, uint32_t now)
{
  if (!cond) {
    *timing = 0;
    return 0;
  }
  if (!*timing) {
    *timing = 1;
    *t0 = now;
  }
  if (now - *t0 < hold_ms)
    return 0;
  *timing = 0;
  return 1;
}

static void raise(alarm_item_t *it, uint32_t now)
{
  it->phase = AP_ACTIVE;
  it->timing = 0;
  it->sounds = 0;
  it->t_start = it->t_sound = now;
}

static void update_cry(alarm_t *a, const alarm_input_t *in, uint32_t now)
{
  alarm_item_t *it = &a->item[AL_CRY];
  if (!in->cry_valid) {   /* unknown is not "quiet": keep the state */
    it->timing = 0;
    return;
  }
  int present = it->phase == AP_ACTIVE || it->phase == AP_ACKED;
  if (!present) {
    if (in->cry == 2) {
      a->cry_peak = in->cry_p;
      raise(it, now);
      emit(a, EV_CRY_START, in->cry_p);
    }
    return;
  }
  if (in->cry_p > a->cry_peak)
    a->cry_peak = in->cry_p;
  if (held(&it->timing, &it->t_change, in->cry != 2, CRY_END_MS, now)) {
    it->phase = it->phase == AP_ACTIVE ? AP_LATCHED : AP_IDLE;
    emit(a, EV_CRY_END, a->cry_peak);
  } else if (it->phase == AP_ACKED && in->cry == 2 && now - it->t_acked >= CRY_REALARM_MS) {
    raise(it, now);
    emit(a, EV_CRY_START, in->cry_p);
  }
}

static void update_env(alarm_t *a, alarm_id_t id, ev_type_t ev, int valid, float value, float excess, float hyst,
                       uint32_t now)
{
  alarm_item_t *it = &a->item[id];
  if (!valid) {
    it->timing = 0;
    return;
  }
  if (it->phase == AP_IDLE) {
    if (held(&it->timing, &it->t_change, excess > 0.0f, ENV_HOLD_MS, now)) {
      raise(it, now);
      emit(a, ev, value);
    }
  } else if (held(&it->timing, &it->t_change, excess < -hyst, ENV_HOLD_MS, now)) {
    it->phase = AP_IDLE;
  }
}

static void update_light(alarm_t *a, const alarm_input_t *in, uint32_t now)
{
  if (!in->lux_valid) {
    a->lux_timing = 0;
    return;
  }
  if (a->dark < 0) {      /* the first reading only sets the state */
    a->dark = in->lux < LUX_DARK;
    return;
  }
  int change = a->dark ? in->lux > LUX_LIGHT : in->lux < LUX_DARK;
  if (held(&a->lux_timing, &a->t_lux, change, LUX_HOLD_MS, now)) {
    a->dark = !a->dark;
    emit(a, a->dark ? EV_DARK : EV_LIGHT, in->lux);
  }
}

static void update_faults(alarm_t *a, const alarm_input_t *in, uint32_t now)
{
  for (int b = 0; b < FLT_BITS; b++) {
    uint32_t bit = 1u << b;
    if (!(FLT_SERIOUS & bit)) {
      a->faults = (a->faults & ~bit) | (in->faults & bit);
      continue;
    }
    int on = (a->faults & bit) != 0;
    int differs = ((in->faults & bit) != 0) != on;
    uint8_t timing = (a->fault_timing & bit) != 0;
    if (held(&timing, &a->t_fault[b], differs, on ? FAULT_OFF_MS : FAULT_ON_MS, now)) {
      a->faults ^= bit;
      if (!on)
        a->fault_sound = 1;
      emit(a, on ? EV_SENSOR_OK : EV_SENSOR_FAULT, (float)b);
    }
    a->fault_timing = (uint8_t)(timing ? a->fault_timing | bit : a->fault_timing & ~bit);
  }
  if (a->net_ok && !in->net_ok)
    a->fault_sound = 1;
  a->net_ok = in->net_ok;
}

void alarm_update(alarm_t *a, const alarm_input_t *in, uint32_t now)
{
  if (a->muted && (int32_t)(now - a->mute_until) >= 0)
    a->muted = 0;
  update_cry(a, in, now);
  update_env(a, AL_TEMP_HIGH, EV_TEMP_HIGH, in->env_valid, in->temp_c, in->temp_c - a->lim.temp_hi, TEMP_HYST, now);
  update_env(a, AL_TEMP_LOW, EV_TEMP_LOW, in->env_valid, in->temp_c, a->lim.temp_lo - in->temp_c, TEMP_HYST, now);
  update_env(a, AL_HUM_HIGH, EV_HUM_HIGH, in->env_valid, in->rh, in->rh - a->lim.rh_hi, RH_HYST, now);
  update_env(a, AL_HUM_LOW, EV_HUM_LOW, in->env_valid, in->rh, a->lim.rh_lo - in->rh, RH_HYST, now);
  update_light(a, in, now);

  if (in->moved && a->moved_armed) {
    a->moved_armed = 0;
    emit(a, EV_MOVED, 1.0f);
  }
  if (!a->moved_armed && held(&a->rest_timing, &a->t_rest, !in->moved, REST_MS, now))
    a->moved_armed = 1;

  update_faults(a, in, now);
  if (a->item[AL_TEST].phase != AP_IDLE && now - a->item[AL_TEST].t_start >= TEST_MS)
    a->item[AL_TEST].phase = AP_IDLE;
}

int alarm_ack(alarm_t *a, uint32_t now)
{
  int n = 0;
  for (int i = 0; i < AL_COUNT; i++) {
    alarm_item_t *it = &a->item[i];
    if (it->phase == AP_ACTIVE) {
      it->phase = i == AL_TEST ? AP_IDLE : AP_ACKED;
      it->t_acked = now;
      n++;
    } else if (it->phase == AP_LATCHED) {
      it->phase = AP_IDLE;
      n++;
    }
  }
  return n;
}

void alarm_mute(alarm_t *a, uint32_t seconds, uint32_t now)
{
  if (seconds > 3600u)
    seconds = 3600u;
  a->muted = seconds != 0;
  a->mute_until = now + seconds * 1000u;
}

void alarm_test(alarm_t *a, uint32_t now)
{
  raise(&a->item[AL_TEST], now);
  emit(a, EV_TEST, 1.0f);
}

/* First sound at once, then every period_ms, at most max sounds in total. */
static int due(alarm_item_t *it, uint32_t period_ms, uint8_t max, uint32_t now)
{
  if (it->phase != AP_ACTIVE || it->sounds >= max)
    return 0;
  if (it->sounds && now - it->t_sound < period_ms)
    return 0;
  it->t_sound = now;
  it->sounds++;
  return 1;
}

alarm_sound_t alarm_sound(alarm_t *a, uint32_t now)
{
  alarm_sound_t s = SND_NONE;
  if (a->fault_sound)
    s = SND_FAULT;
  a->fault_sound = 0;
  for (int i = AL_TEMP_HIGH; i <= AL_HUM_LOW; i++)
    if (due(&a->item[i], 60000u, 5, now))
      s = SND_ENV;
  if (due(&a->item[AL_TEST], TEST_MS, 1, now))
    s = SND_TEST;
  /* every 5 s for 2 min, then every 30 s; silent after about 10 min (the light stays on) */
  alarm_item_t *c = &a->item[AL_CRY];
  if (due(c, c->sounds < 24 ? 5000u : 30000u, 40, now))
    s = SND_CRY;
  return a->muted ? SND_NONE : s;
}

int alarm_top(const alarm_t *a)
{
  for (int i = 0; i < AL_COUNT; i++)
    if (a->item[i].phase == AP_ACTIVE || a->item[i].phase == AP_LATCHED)
      return i;
  return -1;
}

int alarm_any_acked(const alarm_t *a)
{
  for (int i = 0; i < AL_COUNT; i++)
    if (a->item[i].phase == AP_ACKED)
      return 1;
  return 0;
}

alarm_state_t alarm_state(const alarm_t *a)
{
  if (alarm_top(a) >= 0)
    return ST_ALERT;
  return (a->faults & FLT_SERIOUS) || !a->net_ok ? ST_FAULT : ST_NORMAL;
}

const char *alarm_name(const alarm_t *a)
{
  static const char *const names[AL_COUNT] = {"cry", "temp_high", "temp_low", "hum_high", "hum_low", "test"};
  int t = alarm_top(a);
  return t < 0 ? "none" : names[t];
}
