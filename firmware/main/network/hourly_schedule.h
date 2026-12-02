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

#define ARUKA_TELEMETRY_TEST_PERIOD 30
#define ARUKA_TELEMETRY_TEST_GROUPS 30

static inline time_t aruka_telemetry_test_key(time_t now)
{
  return now - now % ARUKA_TELEMETRY_TEST_PERIOD;
}

static inline int aruka_telemetry_test_can_sample(time_t last_slot, time_t slot,
                                                unsigned groups)
{
  return slot > last_slot && groups < ARUKA_TELEMETRY_TEST_GROUPS;
}
