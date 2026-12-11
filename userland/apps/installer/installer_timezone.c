#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "installer_timezone.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int valid_name(const char *name, size_t length)
{
    if (!length || length >= INSTALLER_TIMEZONE_NAME_MAX) return 0;
    int component = 0;
    for (size_t i = 0; i < length; ++i) {
        char c = name[i];
        if (c == '/' && component) {
            component = 0;
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_' || c == '+' || c == '-') {
            component = 1;
        } else {
            return 0;
        }
    }
    return component;
}

static int offset_at_standard_time(time_t now, int32_t *offset)
{
    struct tm local;
    if (!localtime_r(&now, &local)) return -1;
    *offset = local.tm_gmtoff;
    /* Find standard time across a full seasonal cycle. For a zone with no
     * standard period in that span, use the offset in effect now. */
    for (int week = 1; week <= 53 && local.tm_isdst > 0; ++week) {
        time_t sample = now + week * (7 * 24 * 60 * 60);
        if (!localtime_r(&sample, &local)) return -1;
        if (local.tm_isdst == 0) *offset = local.tm_gmtoff;
    }
    return 0;
}

static void format_label(struct installer_timezone *zone)
{
    int64_t offset = zone->utc_offset;
    char sign = offset < 0 ? '-' : '+';
    if (offset < 0) offset = -offset;
    int hours = (int)(offset / 3600);
    int minutes = (int)(offset / 60 % 60);
    int seconds = (int)(offset % 60);
    if (seconds)
        snprintf(zone->label, sizeof(zone->label), "UTC%c%02d:%02d:%02d  %s",
                 sign, hours, minutes, seconds, zone->name);
    else
        snprintf(zone->label, sizeof(zone->label), "UTC%c%02d:%02d  %s",
                 sign, hours, minutes, zone->name);
}

static int timezone_file(const char *path)
{
    FILE *file = fopen(path, "r");
    if (!file) return errno == ENOENT ? 0 : -1;
    char signature[4];
    size_t bytes = fread(signature, 1, sizeof(signature), file);
    int error = ferror(file) ? errno : 0;
    if (fclose(file) < 0) return -1;
    if (error) {
        errno = error;
        return -1;
    }
    return bytes == sizeof(signature) && !memcmp(signature, "TZif", sizeof(signature));
}

static int add_zone(const char *directory, const char *name, time_t now,
                    struct installer_timezone *zones, int *count, int capacity)
{
    if (installer_timezone_find(zones, *count, name) >= 0) return 0;
    char *path;
    if (asprintf(&path, ":%s/%s", directory, name) < 0) return -1;
    int present = timezone_file(path + 1);
    if (present <= 0) {
        free(path);
        return present;
    }
    if (*count >= capacity) {
        free(path);
        errno = ENOSPC;
        return -1;
    }
    int changed = setenv("TZ", path, 1);
    free(path);
    if (changed < 0) return -1;
    tzset();
    struct installer_timezone *zone = &zones[*count];
    if (offset_at_standard_time(now, &zone->utc_offset) < 0) return -1;
    strcpy(zone->name, name);
    format_label(zone);
    ++*count;
    return 0;
}

static int read_zones(const char *directory, FILE *table, time_t now,
                      struct installer_timezone *zones, int capacity)
{
    int count = 0;
    if (add_zone(directory, INSTALLER_TIMEZONE_DEFAULT, now, zones, &count, capacity) < 0)
        return -1;
    if (!count) {
        errno = ENOENT;
        return -1;
    }
    /* IANA's Etc/GMT names use POSIX's west-positive sign convention. */
    for (int hours = -12; hours <= 14; ++hours) {
        if (!hours) continue;
        char name[16];
        snprintf(name, sizeof(name), "Etc/GMT%+d", -hours);
        if (add_zone(directory, name, now, zones, &count, capacity) < 0) return -1;
    }

    char *line = NULL;
    size_t line_capacity = 0;
    ssize_t length;
    int error = 0;
    while ((length = getline(&line, &line_capacity, table)) >= 0) {
        if (line[0] == '#' || memchr(line, '\0', (size_t)length)) continue;
        char *country = strchr(line, '\t');
        char *coordinates = country ? strchr(country + 1, '\t') : NULL;
        if (!coordinates) continue;
        char *name = coordinates + 1;
        size_t name_length = strcspn(name, "\t\r\n");
        if (!valid_name(name, name_length)) continue;
        name[name_length] = '\0';
        if (add_zone(directory, name, now, zones, &count, capacity) < 0) {
            error = errno;
            break;
        }
    }
    if (!error && !feof(table)) error = errno ? errno : EIO;
    free(line);
    if (error) {
        errno = error;
        return -1;
    }
    return count;
}

static int zone_compare(const void *left, const void *right)
{
    const struct installer_timezone *a = left;
    const struct installer_timezone *b = right;
    if (a->utc_offset < b->utc_offset) return -1;
    if (a->utc_offset > b->utc_offset) return 1;
    return strcmp(a->name, b->name);
}

int installer_timezones_load(const char *directory, struct installer_timezone *zones,
                             int capacity)
{
    if (!directory || directory[0] != '/' || !zones || capacity <= 0) {
        errno = EINVAL;
        return -1;
    }
    time_t now = time(NULL);
    if (now == (time_t)-1) return -1;
    const char *original = getenv("TZ");
    char *saved = original ? strdup(original) : NULL;
    if (original && !saved) return -1;

    char *path;
    if (asprintf(&path, "%s/zone.tab", directory) < 0) {
        free(saved);
        return -1;
    }
    FILE *table = fopen(path, "r");
    free(path);
    if (!table) {
        free(saved);
        return -1;
    }
    int count = read_zones(directory, table, now, zones, capacity);
    int error = count < 0 ? errno : 0;
    if (fclose(table) < 0 && !error) error = errno;
    if ((saved ? setenv("TZ", saved, 1) : unsetenv("TZ")) < 0 && !error)
        error = errno;
    tzset();
    free(saved);
    if (error) {
        errno = error;
        return -1;
    }
    qsort(zones, (size_t)count, sizeof(*zones), zone_compare);
    return count;
}

const struct installer_timezone *installer_timezones(int *count)
{
    static struct installer_timezone zones[INSTALLER_TIMEZONE_MAX];
    static int zone_count;
    if (!zone_count) {
        zone_count = installer_timezones_load("/usr/share/zoneinfo", zones,
                                             INSTALLER_TIMEZONE_MAX);
        if (zone_count < 0) {
            fprintf(stderr, "[installer] cannot load time zones: %s\n", strerror(errno));
            zones[0] = (struct installer_timezone){.name = INSTALLER_TIMEZONE_DEFAULT};
            format_label(&zones[0]);
            zone_count = 1;
        }
    }
    *count = zone_count;
    return zones;
}

int installer_timezone_find(const struct installer_timezone *zones, int count,
                            const char *name)
{
    for (int i = 0; i < count; ++i)
        if (!strcmp(zones[i].name, name)) return i;
    return -1;
}
