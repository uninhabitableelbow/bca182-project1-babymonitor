/*
 * task_net.c - Wi-Fi, MQTT, signed messages and commands (docs/contract.md). Lowest application priority:
 * joining and connecting take seconds and may only ever block this task.
 *
 *   join / connect fails -> wait 2 s, doubling to 60 s -> try again; after 5 failed joins the module is reset.
 *   Online: status (retained), telemetry every 5 s, one event at a time from the flash queue (QoS 1);
 *   an event leaves the queue only after the broker's PUBACK.
 * The network name, the password and the key are never printed.
 */
#include <stdio.h>
#include <string.h>

#include "Driver_WiFi.h"
#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "command.h"
#include "json_msg.h"
#include "mqtt_link.h"
#include "p1_secrets.h"
#include "rtc_clock.h"
#include "rw007.h"
#include "stats.h"
#include "task.h"
#include "wifi_netif.h"

#define BASE            "bca182/p1/" DEVICE_ID "/"
#define BROKER_PORT     1883
#define BACKOFF_MIN_MS  2000u
#define BACKOFF_MAX_MS  60000u
#define TELEMETRY_MS    5000u
#define RSSI_MS         30000u
#define PUBACK_MS       8000u
#define JOINS_TO_RESET  5

extern ARM_DRIVER_WIFI Driver_WiFi0;

static const uint8_t hmac_key[] = P1_HMAC_KEY;
static const char topic_telemetry[] = BASE "telemetry", topic_event[] = BASE "event", topic_status[] = BASE "status",
                  topic_cmd[] = BASE "cmd", topic_ack[] = BASE "cmd_ack";
static char msg[MSG_TOTAL_MAX + 1];      /* outgoing */
static char in_msg[MSG_TOTAL_MAX];       /* incoming */
static uint32_t seq;
static volatile int scan_requested;

int net_is_configured(void) { return P1_NET_CONFIGURED; }
void net_request_scan(void) { scan_requested = 1; }

const char *net_state_name(net_state_t s)
{
  static const char *const n[] = {"not configured", "starting", "joining Wi-Fi", "Wi-Fi up, no broker", "online",
                                  "waiting to retry", "module failed", "switched off"};
  return (unsigned)s < sizeof n / sizeof n[0] ? n[s] : "?";
}

static void set_state(net_state_t s)
{
  app_lock();
  g_status.net = s;
  app_unlock();
}

static int wanted(void)
{
  app_lock();
  int w = g_status.wifi_wanted;
  app_unlock();
  return w;
}

static void add(uint32_t *counter)
{
  app_lock();
  (*counter)++;
  app_unlock();
}

static void read_rssi(void)
{
  int v = rw007_get_rssi();
  app_lock();
  g_status.rssi = v < 0 && v >= -128 ? (int16_t)v : 0;
  app_unlock();
}

/* ------------------------------------------------------------------ sending ---- */
static uint32_t boot_number(void)
{
  settings_t s;
  store_get(&s);
  return s.boot;
}

static uint32_t clock_or_zero(void) { return rtc_clock_was_set() ? rtc_clock_unix() : 0; }

static void begin(jw_t *w)
{
  jw_begin(w, msg, MSG_JSON_MAX + 1u);
  jw_uint(w, "v", 1);
  jw_uint(w, "boot", boot_number());
  jw_uint(w, "seq", ++seq);
}

static uint16_t finish(jw_t *w, const char *topic, int qos, int retain)
{
  size_t n = jw_end(w);
  if (n == 0) {
    app_log("message for %s does not fit", topic);
    add(&g_status.tx_errors);
    return 0;
  }
  n = msg_sign(hmac_key, sizeof hmac_key, topic, msg, n);
  uint16_t id = mqtt_link_publish(topic, msg, n, qos, retain);
  add(id ? &g_status.tx_msgs : &g_status.tx_errors);
  return id;
}

static uint16_t send_status(void)
{
  jw_t w;
  begin(&w);
  jw_str(&w, "state", "online");
  jw_str(&w, "fw", DEVICE_FW_VERSION);
  return finish(&w, topic_status, 1, 1);
}

static uint16_t send_telemetry(void)
{
  app_status_t s;
  const char *alarm;
  int muted;
  jw_t w;
  app_status_snapshot(&s);
  app_alarm_info(&alarm, &muted, NULL);
  begin(&w);
  jw_uint(&w, "ts", clock_or_zero());
  jw_fixed(&w, "temp_c", s.temp_c, 1, s.aht_valid);
  jw_fixed(&w, "rh", s.rh, 1, s.aht_valid);
  jw_fixed(&w, "lux", s.lux, 1, s.als_valid);
  jw_fixed(&w, "prox", (float)s.prox, 0, s.als_valid && s.ps_valid);
  jw_fixed(&w, "tilt_deg", s.tilt_deg, 1, s.imu_ok);
  if (s.imu_ok)
    jw_bool(&w, "moved", s.moved);
  else
    jw_fixed(&w, "moved", 0, 0, 0);       /* null */
  jw_fixed(&w, "cry_p", s.cry_p, 2, s.cry_valid);
  jw_str(&w, "cry", cry_state_name(s.cry_valid ? s.cry : 0));
  jw_str(&w, "alarm", alarm);
  jw_bool(&w, "muted", muted);
  jw_fixed(&w, "rssi", (float)s.rssi, 0, s.rssi != 0);
  jw_uint(&w, "up_s", xTaskGetTickCount() / 1000u);
  jw_uint(&w, "heap_min", xPortGetMinimumEverFreeHeapSize());
  jw_uint(&w, "faults", s.faults);
  return finish(&w, topic_telemetry, 0, 0);
}

static uint32_t event_age_s(const logrec_t *r, uint32_t boot)
{
  uint32_t up_ms = xTaskGetTickCount();
  if (r->boot == boot)
    return (up_ms - r->uptime_ms) / 1000u;
  uint32_t now = clock_or_zero();
  if (r->clock_set && now)
    return now > r->unix_s ? now - r->unix_s : 0;
  return up_ms / 1000u;   /* from an earlier boot and no clock: at least this old */
}

static uint16_t send_event(const logrec_t *r)
{
  jw_t w;
  char id[24];
  uint32_t boot = boot_number();
  snprintf(id, sizeof id, "%lu-%lu", (unsigned long)r->boot, (unsigned long)r->evn);
  begin(&w);
  jw_uint(&w, "ts", r->clock_set ? r->unix_s : 0);
  jw_str(&w, "id", id);
  jw_str(&w, "type", ev_name(r->type));
  jw_fixed(&w, "value", r->value, 2, 1);
  jw_uint(&w, "age_s", event_age_s(r, boot));
  return finish(&w, topic_event, 1, 0);
}

static uint16_t send_ack(const char *cid, const char *err)
{
  jw_t w;
  const char *alarm;
  int muted;
  app_alarm_info(&alarm, &muted, NULL);
  begin(&w);
  jw_str(&w, "cid", cid);
  jw_bool(&w, "ok", err[0] == '\0');
  jw_str(&w, "err", err);
  jw_str(&w, "alarm", alarm);
  jw_bool(&w, "muted", muted);
  return finish(&w, topic_ack, 1, 0);
}

/* ----------------------------------------------------------------- commands ---- */
static const char *execute(const command_t *c)
{
  switch (c->kind) {
  case CMD_ACK:
    app_alarm_ack(0);
    return "";
  case CMD_MUTE:
    app_alarm_mute(c->seconds);
    return "";
  case CMD_TEST:
    app_alarm_test();
    return "";
  case CMD_SET_LIMITS:
    alarm_set_limits(&c->limits);
    event_post(EV_LIMITS, 0);
    return store_save_limits(&c->limits) ? "" : "active, but not saved";
  case CMD_TIME:
    if (!rtc_clock_set_unix(c->ts))
      return "clock error";
    event_post(EV_CLOCK_SET, 0);
    return "";
  default:
    return "unknown command";
  }
}

/* Returns 0 if the connection failed while answering. */
static int handle_command(size_t len)
{
  size_t json = msg_verify(hmac_key, sizeof hmac_key, topic_cmd, sizeof topic_cmd - 1u, in_msg, len);
  command_t c;
  limits_t current;
  const char *err = "";
  alarm_get_limits(&current);
  if (json == 0 || !command_parse(in_msg, json, &current, &c, &err)) {
    add(&g_status.rx_bad);
    app_log("command dropped: %s", json ? "no usable cid or n" : "bad or missing signature");
    return 1;
  }
  settings_t s;
  store_get(&s);
  switch (command_check_n(s.last_n, s.last_cid, &c)) {
  case SEQ_REPLAY:
    add(&g_status.rx_bad);
    app_log("command %s rejected: old number (replay)", c.cid);
    return send_ack(c.cid, "old n") != 0;
  case SEQ_DUPLICATE:
    app_log("command %s: repeated delivery, answered again", c.cid);
    return send_ack(c.cid, err) != 0;
  default:
    break;
  }
  store_save_command(c.n, c.cid);      /* before it runs: a reset can not run it twice */
  if (err[0] == '\0')
    err = execute(&c);
  add(&g_status.rx_cmds);
  event_post(EV_COMMAND, (float)c.kind);
  app_log("command %s kind %d: %s", c.cid, (int)c.kind, err[0] ? err : "ok");
  return send_ack(c.cid, err) != 0;
}

/* ------------------------------------------------------------------- online ---- */
static void online_loop(void)
{
  logrec_t rec;
  uint32_t ref = 0, t_sent = 0, t_retry = xTaskGetTickCount();
  uint16_t in_flight = 0;
  uint32_t due = xTaskGetTickCount(), t_rssi = due;
  if (!send_status())
    return;
  while (Driver_WiFi0.IsConnected() && wanted() && !scan_requested) {
    if (mqtt_link_poll() != 0)
      return;
    size_t len = mqtt_link_next_message(in_msg, sizeof in_msg);
    if (len && !handle_command(len))
      return;

    uint16_t id;
    uint8_t reason;
    uint32_t now = xTaskGetTickCount();
    while (mqtt_link_next_ack(&id, &reason)) {
      if (!in_flight || id != in_flight)
        continue;
      in_flight = 0;
      if (reason < 0x80u && reason != 0x10u) {
        store_mark_sent(ref);
      } else {           /* 0x10: nobody subscribed, so the backend did not get it: keep it and try again */
        t_retry = now + (reason == 0x10u ? 10000u : 30000u);
        if (reason != 0x10u)
          app_log("event refused by the broker (0x%02X), kept", reason);
      }
      app_lock();
      g_status.no_backend = reason == 0x10u;
      app_unlock();
    }
    if (in_flight && now - t_sent > PUBACK_MS) {
      app_log("MQTT: no PUBACK, reconnecting");
      return;
    }
    if (!in_flight && (int32_t)(now - t_retry) >= 0 && store_next_event(&rec, &ref)) {
      in_flight = send_event(&rec);
      t_sent = now;
      if (!in_flight)
        return;
    }
    if ((int32_t)(now - due) >= 0) {
      period_mark(PM_TELEMETRY, (now - due) * 1000u);
      due = now - due > TELEMETRY_MS ? now + TELEMETRY_MS : due + TELEMETRY_MS;
      if (!send_telemetry())
        return;
    }
    if (now - t_rssi >= RSSI_MS) {
      t_rssi = now;
      read_rssi();
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

/* -------------------------------------------------------------------- task ---- */
static void wait_backoff(uint32_t *backoff, const char *what)
{
  app_log("network: %s, next try in %lu s (local alarms keep working)", what, (unsigned long)(*backoff / 1000u));
  for (uint32_t t = 0; t < *backoff && wanted() && !scan_requested; t += 250u)
    vTaskDelay(pdMS_TO_TICKS(250));
  *backoff = *backoff * 2u > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : *backoff * 2u;
}

static void start_module(void)
{
  uint32_t backoff = BACKOFF_MIN_MS;
  for (;;) {
    set_state(NET_STARTING);
    Driver_WiFi0.Initialize(NULL);
    if (Driver_WiFi0.PowerControl(ARM_POWER_FULL) == ARM_DRIVER_OK)
      break;
    set_state(NET_MODULE_FAILED);
    wait_backoff(&backoff, "the Wi-Fi module did not start");
    scan_requested = 0;
  }
  char module[40];
  if (Driver_WiFi0.GetModuleInfo(module, sizeof module) == ARM_DRIVER_OK)
    app_log("Wi-Fi module: %s", module);
}

void task_net(void *arg)
{
  (void)arg;
  while (!store_ready())          /* the boot number and the last command number come from the flash */
    vTaskDelay(pdMS_TO_TICKS(50));
  start_module();
  if (!P1_NET_CONFIGURED)
    app_log("no network settings in this build: running offline");

  const ARM_WIFI_CONFIG_t wifi = {.ssid = P1_WIFI_SSID, .pass = P1_WIFI_PASSWORD, .security = ARM_WIFI_SECURITY_UNKNOWN,
                                  .wps_method = ARM_WIFI_WPS_METHOD_NONE};
  static const mqtt_link_config_t mqtt = {
    .host = P1_BROKER_HOST, .port = BROKER_PORT, .client_id = DEVICE_ID, .user = P1_MQTT_USER,
    .password = P1_MQTT_PASS, .will_topic = topic_status, .will_payload = "{\"state\":\"offline\"}",
    .command_topic = topic_cmd,
  };
  uint32_t backoff = BACKOFF_MIN_MS;
  int failed_joins = 0;
  for (;;) {
    if (scan_requested) {
      scan_requested = 0;
      wifi_netif_scan_and_log();
    }
    if (!P1_NET_CONFIGURED || !wanted()) {
      if (Driver_WiFi0.IsConnected()) {
        Driver_WiFi0.Deactivate(0);
        app_log("Wi-Fi switched off (offline test)");
      }
      set_state(P1_NET_CONFIGURED ? NET_OFF : NET_NOT_CONFIGURED);
      backoff = BACKOFF_MIN_MS;
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }
    if (!Driver_WiFi0.IsConnected()) {
      set_state(NET_JOINING);
      app_log("Wi-Fi: joining the configured network");
      int32_t r = Driver_WiFi0.Activate(0, &wifi);
      if (r != ARM_DRIVER_OK) {
        set_state(NET_WAITING);
        if (++failed_joins % JOINS_TO_RESET == 0) {
          app_log("Wi-Fi: %d failed joins, resetting the module", failed_joins);
          wifi_netif_start();
        }
        wait_backoff(&backoff, r == ARM_DRIVER_ERROR_TIMEOUT ? "no DHCP address" : "Wi-Fi join failed");
        continue;
      }
      failed_joins = 0;
      app_log("Wi-Fi: joined, DHCP address received");
      uint32_t ip, mask, gw, dns;
      wifi_netif_get_addr(&ip, &mask, &gw, &dns);
      app_lock();
      g_status.net_ip = ip;
      app_unlock();
      read_rssi();
    }
    set_state(NET_WIFI_UP);
    if (mqtt_link_connect(&mqtt) != 0) {
      wait_backoff(&backoff, "broker not reachable");
      continue;
    }
    uint32_t t_up = xTaskGetTickCount();
    set_state(NET_ONLINE);
    add(&g_status.connects);
    event_post(EV_NET_UP, 0);
    online_loop();
    mqtt_link_close();
    set_state(Driver_WiFi0.IsConnected() ? NET_WIFI_UP : NET_WAITING);
    event_post(EV_NET_DOWN, 0);
    if (xTaskGetTickCount() - t_up > 30000u)   /* a connection that breaks at once must not cause fast retries */
      backoff = BACKOFF_MIN_MS;
    if (wanted() && !scan_requested)
      wait_backoff(&backoff, "connection lost");
  }
}
