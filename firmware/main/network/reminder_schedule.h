#pragma once

#include <time.h>

#define ARUKA_SCHEDULE_TZ "EST5EDT,M3.2.0/2,M11.1.0/2"
#define ARUKA_REMINDER_SLOT_MINUTES 10
#define ARUKA_REMINDER_SLOT_SECONDS (ARUKA_REMINDER_SLOT_MINUTES * 60)

// Floor to a ten-minute boundary while keeping both occurrences of a repeated local slot.
static inline time_t aruka_reminder_slot_key(time_t now)
{
  struct tm local;
  if (!localtime_r(&now, &local)) return 0;
  return now - (local.tm_min % ARUKA_REMINDER_SLOT_MINUTES) * 60 - local.tm_sec;
}
