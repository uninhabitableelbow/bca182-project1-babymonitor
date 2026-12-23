/*
 * app.h - baby monitor application: shared state, tasks and the functions between them.
 *
 * Task table (FreeRTOS priorities, higher runs first; reasons in NOTES.md):
 *   audio    47  DMA interrupt every 32 ms       stereo block -> mono, level meter -> cry queue
 *   imu      45  every 20 ms                     ICM20608 -> tilt, moved
 *   alarm    38  every 20 ms                     keys, alarm rules, matrix, LEDs, buzzer, watchdog
 *   cry      30  cry queue                       classifier and confirmation
 *   env      26  every 1 s                       AP3216C 1 s, AHT 2 s, codec set-up, optional LCD page
 *   console  22  UART input                      commands
 *   logger   20  event queue                     flash log = offline queue, settings
 *   net      18  own loop                        Wi-Fi, MQTT, signed messages, commands
 * Library tasks: wifi_xfer 40 and tcpip 40, wifi_handle 32 (RW007, lwIP), Tmr Svc 2, IDLE 0.
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>

#include "alarm.h"
#include "audio_level.h"
#include "events.h"
#include "flashlog.h"
#include "alert_limits.h"
#include "settings.h"

#define DEVICE_FW_VERSION "p1-1.0"
#define DEVICE_ID         "babymon-01"

void app_init(void);              /* creates every queue, mutex and task (from MX_FREERTOS_Init) */
void app_boot_mark(const char *text);
void app_fault_dump(const uint32_t *frame);
void app_boot_report_previous(void);
int app_reset_cause(void);        /* 0 unknown 1 power-on 2 reset pin 3 software 4 watchdog 5 brown-out */
const char *app_reset_cause_name(void);

void task_audio(void *arg);
void task_imu(void *arg);
void task_alarm(void *arg);
void task_cry(void *arg);
void task_env(void *arg);
void task_console(void *arg);
void task_logger(void *arg);
void task_net(void *arg);

/* ------------------------------------------------------------------- shared status ---- */
typedef enum { NET_NOT_CONFIGURED = 0, NET_STARTING, NET_JOINING, NET_WIFI_UP, NET_ONLINE, NET_WAITING, NET_MODULE_FAILED,
               NET_OFF } net_state_t;

/* Fault injection for controlled failure tests (console "fault ..."). */
#define INJ_IMU   (1u << 0)
#define INJ_ALS   (1u << 1)
#define INJ_AHT   (1u << 2)
#define INJ_MIC   (1u << 3)
#define INJ_FLASH (1u << 4)
#define INJ_HANG  (1u << 5)

typedef struct {
  uint32_t inject;

  /* imu task */
  uint8_t imu_ok, moved;
  float tilt_deg, acc[3];
  uint32_t imu_fail, imu_reinit;

  /* env task */
  uint8_t aht_ok, aht_valid, als_ok, als_valid, ps_valid, codec_ok;
  float temp_c, rh, lux;
  uint16_t prox;
  uint32_t aht_fail, als_fail;

  /* audio task */
  uint8_t mic_ok;
  audio_level_t level;
  uint32_t audio_blocks, audio_lost, audio_restarts;   /* lost = blocks that never reached the classifier */
  uint32_t audio_lost_tick;
  uint32_t audio_free_min;   /* fewest free buffer blocks since `stats reset` */

  /* cry task */
  uint8_t cry_valid, cry;    /* cry: 0 none, 1 possible, 2 crying */
  float cry_p;
  uint32_t cry_windows;

  /* alarm task */
  uint32_t faults;           /* contract bits, not debounced */
  uint8_t muted, matrix_ok;

  /* logger task */
  uint8_t flash_ok;
  uint32_t boot, pending, lost_events;

  /* net task */
  net_state_t net;
  int16_t rssi;              /* 0 = unknown */
  uint32_t net_ip;
  uint32_t tx_msgs, tx_errors, rx_cmds, rx_bad, connects;
  uint8_t no_backend;        /* the broker said that nobody receives our events */
  uint8_t wifi_wanted;
} app_status_t;

extern app_status_t g_status;
void app_lock(void);         /* critical section: copy in / copy out only, no calls */
void app_unlock(void);
void app_status_snapshot(app_status_t *out);

/* ------------------------------------------------------------------- watchdog ---- */
#define HB_AUDIO (1u << 0)
#define HB_IMU   (1u << 1)
#define HB_CRY   (1u << 2)
#define HB_ALARM (1u << 3)
#define HB_ALL   (HB_AUDIO | HB_IMU | HB_CRY | HB_ALARM)
void app_heartbeat(uint32_t bit);
void app_watchdog_service(void);   /* alarm task, once per second */

/* ---------------------------------------------------------------------- store.c ---- */
void store_init_queue(void);
/* Any task, never blocks. Returns the event number (the N of "boot-N"), or 0 if the queue was full. */
uint32_t event_post(ev_type_t type, float value);
int store_ready(void);             /* boot number and settings are known */
void store_get(settings_t *out);
int store_save_command(uint64_t n, const char *cid);
int store_save_limits(const limits_t *l);
int store_next_event(logrec_t *r, uint32_t *ref);
void store_mark_sent(uint32_t ref);
void store_dump(int n);
int store_erase_log(void);

/* ----------------------------------------------------------------- task_alarm.c ---- */
void alarm_module_init(void);
void alarm_get_limits(limits_t *out);
void alarm_set_limits(const limits_t *l);
int app_alarm_ack(int local);      /* returns the number of alarms acknowledged */
void app_alarm_mute(uint32_t seconds);
void app_alarm_test(void);
void app_alarm_info(const char **name, int *muted, alarm_state_t *state);
void app_show_status(void);

/* ---------------------------------------------------------------------- others ---- */
void imu_request_reference(void);  /* the current position becomes tilt 0 */
void env_stream(int on);
void net_request_scan(void);
const char *net_state_name(net_state_t s);
int net_is_configured(void);
const char *cry_state_name(int s);
void lcd_page_start(int force);
void lcd_page_update(void);

#endif /* APP_H */
