#include "timeutil.h"

uint32_t time_to_unix(const rtc_time_t *t)
{
  int y = t->year - (t->month <= 2);
  unsigned m = t->month, era = (unsigned)y / 400u, yoe = (unsigned)y - era * 400u;
  unsigned doy = (153u * (m > 2 ? m - 3u : m + 9u) + 2u) / 5u + t->day - 1u;
  unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  uint32_t days = era * 146097u + doe - 719468u;
  return days * 86400u + t->hour * 3600u + t->minute * 60u + t->second;
}

void time_from_unix(uint32_t s, rtc_time_t *t)
{
  uint32_t z = s / 86400u + 719468u, r = s % 86400u;
  uint32_t era = z / 146097u, doe = z - era * 146097u;
  uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  uint32_t mp = (5u * doy + 2u) / 153u;
  t->day = (uint8_t)(doy - (153u * mp + 2u) / 5u + 1u);
  t->month = (uint8_t)(mp < 10u ? mp + 3u : mp - 9u);
  t->year = (uint16_t)(yoe + era * 400u + (t->month <= 2));
  t->hour = (uint8_t)(r / 3600u);
  t->minute = (uint8_t)(r / 60u % 60u);
  t->second = (uint8_t)(r % 60u);
}

int time_is_valid(const rtc_time_t *t)
{
  static const uint8_t dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (t->year < 2000 || t->year > 2099 || t->month < 1 || t->month > 12 || t->hour > 23 || t->minute > 59 ||
      t->second > 59)
    return 0;
  int days = dim[t->month - 1] + (t->month == 2 && t->year % 4 == 0);
  return t->day >= 1 && t->day <= days;
}
