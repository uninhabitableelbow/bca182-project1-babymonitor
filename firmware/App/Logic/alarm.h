/*
 * alarm.h - alarm rules, no hardware and no RTOS (unit tests: test/test_alarm).
 *
 * Every alarm goes  IDLE -> ACTIVE -> (acknowledge) -> ACKED -> IDLE when its cause is gone.
 * A cry that stops before anybody acknowledged it stays visible as LATCHED (silent).
 *   cry        starts at once when the classifier confirmed it; ends after 10 s without confirmed cry;
 *              an acknowledged cry that goes on for 2 min alarms again (new cry_start)
 *   temp / hum over the limit for 10 s; clears 0.5 degC / 2 %RH inside the limit for 10 s
 *   dark/light below 5 lux / above 15 lux for 10 s: event only, no alarm
 *   moved      event on the rising edge, again only after 5 s at rest
 *   faults     2 s to raise, 5 s to clear: sensor_fault / sensor_ok events with the bit number as value
 * State shown to the user: alert, else fault (device fault or no network), else normal.
 */
#ifndef ALARM_H
#define ALARM_H

#include <stdint.h>

#include "events.h"
#include "alert_limits.h"

typedef enum { AL_CRY = 0, AL_TEMP_HIGH, AL_TEMP_LOW, AL_HUM_HIGH, AL_HUM_LOW, AL_TEST, AL_COUNT } alarm_id_t;
typedef enum { AP_IDLE = 0, AP_ACTIVE, AP_LATCHED, AP_ACKED } alarm_phase_t;
typedef enum { ST_NORMAL = 0, ST_ALERT, ST_FAULT } alarm_state_t;
typedef enum { SND_NONE = 0, SND_CRY, SND_ENV, SND_FAULT, SND_TEST } alarm_sound_t;

typedef struct {
  uint8_t cry_valid;    /* 0 = microphone fault or no result yet: the cry state is unknown */
  uint8_t cry;          /* 0 none, 1 possible, 2 crying (confirmed) */
  float cry_p;
  uint8_t env_valid;
  float temp_c, rh;
  uint8_t lux_valid;
  float lux;
  uint8_t moved;
  uint32_t faults;      /* contract bits */
  uint8_t net_ok;       /* backend reachable */
} alarm_input_t;

typedef void (*alarm_emit_t)(void *ctx, ev_type_t type, float value);

typedef struct {
  uint8_t phase;        /* alarm_phase_t */
  uint8_t timing;       /* a debounce timer runs */
  uint32_t t_change;    /* start of the debounce */
  uint32_t t_start, t_acked, t_sound;
  uint8_t sounds;
} alarm_item_t;

typedef struct {
  limits_t lim;
  alarm_item_t item[AL_COUNT];
  float cry_peak;
  int8_t dark;          /* -1 unknown, 0 light, 1 dark */
  uint8_t lux_timing;
  uint32_t t_lux;
  uint8_t moved_armed, rest_timing;
  uint32_t t_rest;
  uint32_t faults;      /* debounced */
  uint32_t t_fault[FLT_BITS];
  uint8_t fault_timing; /* bit per fault bit */
  uint8_t net_ok;
  uint8_t fault_sound;  /* one beep is due */
  uint8_t muted;
  uint32_t mute_until;
  alarm_emit_t emit;
  void *ctx;
} alarm_t;

void alarm_init(alarm_t *a, const limits_t *lim, alarm_emit_t emit, void *ctx);
void alarm_update(alarm_t *a, const alarm_input_t *in, uint32_t now_ms);   /* call every 20-1000 ms */
int alarm_ack(alarm_t *a, uint32_t now_ms);   /* returns how many alarms were acknowledged */
void alarm_mute(alarm_t *a, uint32_t seconds, uint32_t now_ms);   /* 0 = sound on again */
void alarm_test(alarm_t *a, uint32_t now_ms);
alarm_sound_t alarm_sound(alarm_t *a, uint32_t now_ms);   /* the sound to start now, or SND_NONE */

alarm_state_t alarm_state(const alarm_t *a);
int alarm_top(const alarm_t *a);              /* alarm_id_t that needs attention, or -1 */
int alarm_any_acked(const alarm_t *a);        /* an acknowledged cause is still present */
const char *alarm_name(const alarm_t *a);     /* contract field "alarm" */

#endif
