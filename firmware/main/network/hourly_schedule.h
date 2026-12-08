#pragma once

#include <time.h>

#define ARUKA_SCHEDULE_TZ "EST5EDT,M3.2.0/2,M11.1.0/2"

// Subtract elapsed local minutes/seconds from the instant. Repeated
// wall-clock hours retain their distinct UTC keys at fall-back.
static inline time_t aruka_hour_key(time_t now)
{
  struct tm local;
  if (!localtime_r(&now, &local)) return 0;
  return now - local.tm_min * 60 - local.tm_sec;
}
