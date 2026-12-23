/*
 * lcd_page.c - optional status page on the LCD. The panel of this board stayed white in Lab 2 and Lab 4, so
 * nothing depends on it: if the controller does not answer, the backlight and the page stay off
 * (console "lcd on" draws anyway).
 */
#include <stdio.h>

#include "app.h"
#include "app_log.h"
#include "lcd_st7789.h"
#include "rtc_clock.h"

static volatile int request, active;

static void start(int force)
{
  uint32_t id = lcd_init();
  active = (id != 0 && id != 0xFFFFFFu) || force;
  lcd_backlight(active);
  app_log("LCD: id %06lX - page %s", (unsigned long)id, active ? "on" : "off (no answer from the panel)");
  if (active)
    lcd_fill(C_BLACK);
}

/* From the env task at start-up (force = 0) or from the console (force = 1: done by the env task later). */
void lcd_page_start(int force)
{
  if (force)
    request = 1;
  else
    start(0);
}

static void line(int row, uint16_t color, const char *text) { lcd_text_field(4, 4 + row * 26, 232, text, 2, color, C_BLACK); }

void lcd_page_update(void)
{
  if (request) {
    request = 0;
    start(1);
  }
  if (!active)
    return;
  app_status_t s;
  char b[40];
  const char *alarm;
  int muted;
  alarm_state_t st;
  static const char *const names[] = {"NORMAL", "ALERT", "FAULT"};
  static const uint16_t colors[] = {C_GREEN, C_RED, C_AMBER};
  app_status_snapshot(&s);
  app_alarm_info(&alarm, &muted, &st);
  snprintf(b, sizeof b, "%s %s%s", names[st], st == ST_ALERT ? alarm : "", muted ? " MUTE" : "");
  line(0, colors[st], b);
  snprintf(b, sizeof b, "Cry: %s", s.cry_valid ? cry_state_name(s.cry) : "unknown");
  line(1, s.cry == 2 ? C_RED : C_WHITE, b);
  if (s.aht_valid)
    snprintf(b, sizeof b, "%.1f C  %.0f %%RH", (double)s.temp_c, (double)s.rh);
  else
    snprintf(b, sizeof b, "Temp/RH: fault");
  line(2, s.aht_valid ? C_WHITE : C_AMBER, b);
  if (s.als_valid)
    snprintf(b, sizeof b, "Light %.0f lux", (double)s.lux);
  else
    snprintf(b, sizeof b, "Light: fault");
  line(3, s.als_valid ? C_WHITE : C_AMBER, b);
  snprintf(b, sizeof b, "Tilt %.0f%s", (double)s.tilt_deg, s.moved ? " MOVED" : "");
  line(4, s.imu_ok ? C_WHITE : C_AMBER, b);
  snprintf(b, sizeof b, "Net: %s", net_state_name(s.net));
  line(5, s.net == NET_ONLINE ? C_WHITE : C_AMBER, b);
  snprintf(b, sizeof b, "Faults 0x%02lX", (unsigned long)s.faults);
  line(6, s.faults ? C_AMBER : C_GREY, b);
  rtc_clock_format(b, sizeof b);
  line(7, C_GREY, b);
}
