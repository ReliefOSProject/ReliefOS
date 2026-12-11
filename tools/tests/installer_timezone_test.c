/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../userland/apps/installer/installer_timezone.h"

static const struct installer_timezone *expect_zone(const struct installer_timezone *zones,
                                                     int count, const char *name, int offset)
{
    int index = installer_timezone_find(zones, count, name);
    assert(index >= 0 && zones[index].utc_offset == offset);
    return &zones[index];
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    assert(setenv("TZ", "Asia/Tokyo", 1) == 0);
    tzset();
    struct installer_timezone zones[INSTALLER_TIMEZONE_MAX];
    int count = installer_timezones_load(argv[1], zones,
                                         INSTALLER_TIMEZONE_MAX);
    assert(count == 33); /* 27 fixed offsets and six distinct geographic zones. */
    assert(!strcmp(getenv("TZ"), "Asia/Tokyo"));
    time_t epoch = 0;
    struct tm local;
    assert(localtime_r(&epoch, &local) && local.tm_hour == 9);
    assert(!strcmp(zones[0].name, "Etc/GMT+12") &&
           zones[0].utc_offset == -12 * 3600);
    assert(!strcmp(zones[count - 1].name, "Etc/GMT-14") &&
           zones[count - 1].utc_offset == 14 * 3600);

    for (int i = 1; i < count; ++i) {
        assert(zones[i - 1].utc_offset <= zones[i].utc_offset);
        if (zones[i - 1].utc_offset == zones[i].utc_offset)
            assert(strcmp(zones[i - 1].name, zones[i].name) < 0);
    }
    expect_zone(zones, count, "America/Los_Angeles", -8 * 3600);
    expect_zone(zones, count, "Europe/Berlin", 3600);
    expect_zone(zones, count, "Australia/Sydney", 10 * 3600);
    expect_zone(zones, count, "Pacific/Chatham", 12 * 3600 + 45 * 60);
    assert(!strcmp(expect_zone(zones, count, "America/New_York", -5 * 3600)->label,
                   "UTC-05:00  America/New_York"));
    assert(!strcmp(expect_zone(zones, count, "Asia/Kathmandu", 5 * 3600 + 45 * 60)->label,
                   "UTC+05:45  Asia/Kathmandu"));
    assert(!strcmp(expect_zone(zones, count, INSTALLER_TIMEZONE_DEFAULT, 0)->label,
                   "UTC+00:00  Etc/UTC"));

    struct installer_timezone too_small[2];
    assert(installer_timezones_load(argv[1], too_small, 2) == -1 &&
           errno == ENOSPC);
    assert(!strcmp(getenv("TZ"), "Asia/Tokyo"));
    assert(installer_timezones_load("/not/a/time-zone/database", zones,
                                    INSTALLER_TIMEZONE_MAX) == -1 && errno == ENOENT);
    assert(!strcmp(getenv("TZ"), "Asia/Tokyo"));
    assert(unsetenv("TZ") == 0);
    assert(installer_timezones_load(argv[1], zones, INSTALLER_TIMEZONE_MAX) == count);
    assert(getenv("TZ") == NULL);
    puts("PASS installer time-zone ordering, fractional offsets, DST, invalid entries and TZ restoration");
    return 0;
}
