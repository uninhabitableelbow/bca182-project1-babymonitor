/* rtc_clock.h - calendar RTC (LSE 32.768 kHz, LSI fallback) and battery-backed settings. */
#ifndef RTC_CLOCK_H
#define RTC_CLOCK_H

#include <stdint.h>

#include "timeutil.h"

/* Call from main() BEFORE any FreeRTOS object is created (uses HAL_Delay timeouts). */
void rtc_clock_init(void);
int rtc_clock_get(rtc_time_t *t);
int rtc_clock_set(const rtc_time_t *t);
int rtc_clock_set_unix(uint32_t s);       /* also marks the clock as set */
uint32_t rtc_clock_unix(void);            /* seconds since 1970-01-01 (UTC) */
const char *rtc_clock_source(void);       /* "LSE", "LSI" or "none" */
int rtc_clock_was_set(void);              /* 0 until the time was set once (backup domain flag) */
void rtc_clock_mark_set(void);
void rtc_clock_format(char *buf, int size);   /* "YYYY-MM-DD HH:MM:SS" */

/* Three words that survive a reset (not a power loss without a coin cell): second copy of the boot counter
 * and of the last command number, used when the flash fails. */
#define RTC_BACKUPS 3
uint32_t rtc_backup_get(int i);
void rtc_backup_set(int i, uint32_t v);

#endif
