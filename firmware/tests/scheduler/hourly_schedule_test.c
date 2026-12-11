#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdlib.h>
#include "network/reminder_schedule.h"

static void check(time_t instant, time_t key, int hour, int minute, int dst)
{
    assert(aruka_reminder_slot_key(instant) == key);
    struct tm local;
    assert(localtime_r(&key, &local));
    assert(local.tm_hour == hour && local.tm_min == minute && local.tm_sec == 0);
    assert(local.tm_isdst == dst);
}

int main(void)
{
    assert(setenv("TZ", ARUKA_SCHEDULE_TZ, 1) == 0);
    tzset();
    // 2026-03-08 at 06:59:59Z (01:59:59 EST) and 07:00:00Z (03:00 EDT).
    for (int minute = 0; minute < 60; minute += 10) {
        time_t key = 1772949600 + minute * 60;
        check(key, key, 1, minute, 0);
        check(key + 599, key, 1, minute, 0);
    }
    check(1772953200, 1772953200, 3, 0, 1);
    // 2026-11-01 has two different local 01:30 instants.
    check(1793511000, 1793511000, 1, 30, 1);
    check(1793512799, 1793512200, 1, 50, 1);
    check(1793512800, 1793512800, 1, 0, 0);
    check(1793514600, 1793514600, 1, 30, 0);
}
