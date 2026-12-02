#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "network/hourly_schedule.h"

static void check(time_t instant, time_t key, int expected_local_hour, int expected_dst)
{
    assert(aruka_hour_key(instant) == key);
    struct tm local;
    assert(localtime_r(&key, &local));
    assert(local.tm_hour == expected_local_hour && local.tm_min == 0 && local.tm_sec == 0);
    assert(local.tm_isdst == expected_dst);
}

int main(void)
{
    assert(setenv("TZ", ARUKA_SCHEDULE_TZ, 1) == 0);
    tzset();
    // 2026-03-08 at 06:59:59Z (01:59:59 EST) and 07:00:00Z (03:00 EDT).
    check(1772953199, 1772949600, 1, 0);
    check(1772953200, 1772953200, 3, 1);
    // 2026-11-01 has two different local 01:30 instants.
    check(1793511000, 1793509200, 1, 1);
    check(1793514600, 1793512800, 1, 0);
    assert(aruka_hour_key(1793512800) > aruka_hour_key(1793512799));
    const time_t first = 1793512800;
    time_t previous = first - 30;
    for (unsigned group = 0; group < 30; ++group) {
        time_t slot = aruka_telemetry_test_key(first + group * 30 + 12);
        assert(slot == first + group * 30);
        assert(aruka_telemetry_test_can_sample(previous, slot, group));
        assert(!aruka_telemetry_test_can_sample(slot, slot, group + 1));
        assert(!aruka_telemetry_test_can_sample(slot, previous, group + 1));
        previous = slot;
    }
    assert(!aruka_telemetry_test_can_sample(previous, previous + 30, 30));
}
