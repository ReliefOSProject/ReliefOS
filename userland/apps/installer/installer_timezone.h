#ifndef RELIEFOS_INSTALLER_TIMEZONE_H
#define RELIEFOS_INSTALLER_TIMEZONE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define INSTALLER_TIMEZONE_DEFAULT "Etc/UTC"
#define INSTALLER_TIMEZONE_MAX 512
#define INSTALLER_TIMEZONE_NAME_MAX 64
#define INSTALLER_TIMEZONE_LABEL_MAX 128

struct installer_timezone {
    char name[INSTALLER_TIMEZONE_NAME_MAX];
    char label[INSTALLER_TIMEZONE_LABEL_MAX];
    int32_t utc_offset;
};

/** @brief Load IANA zones and sort them by standard UTC offset.
 * @param directory Absolute path to the zoneinfo directory containing zone.tab.
 * @param zones Caller-owned array receiving the ordered zone records.
 * @param capacity Number of available records in @p zones.
 * @return Positive zone count, or -1 with errno set on failure.
 * @note Call before starting other threads or installation jobs. This function
 * temporarily selects each time zone using the process's TZ environment variable.
 */
int installer_timezones_load(const char *directory, struct installer_timezone *zones,
                             int capacity);

/** @brief Load the installer's choices once, using UTC if the database fails.
 * @param count Receives the number of choices.
 * @return Borrowed choices valid for the rest of the process.
 */
const struct installer_timezone *installer_timezones(int *count);

/** @brief Find a zone by IANA name.
 * @param zones Ordered caller-owned zone array.
 * @param count Number of entries in @p zones.
 * @param name IANA name to find.
 * @return Matching index or -1.
 */
int installer_timezone_find(const struct installer_timezone *zones, int count,
                            const char *name);

#ifdef __cplusplus
}
#endif

#endif
