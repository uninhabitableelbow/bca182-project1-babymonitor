/* timeutil.h - UTC calendar <-> Unix seconds (Howard Hinnant's public-domain algorithms). */
#ifndef TIMEUTIL_H
#define TIMEUTIL_H

#include <stdint.h>

typedef struct {
  uint16_t year;
  uint8_t month, day, hour, minute, second;
} rtc_time_t;

uint32_t time_to_unix(const rtc_time_t *t);
void time_from_unix(uint32_t s, rtc_time_t *t);
int time_is_valid(const rtc_time_t *t);   /* 2000..2099 and a real calendar date */

#endif
