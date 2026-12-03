#include <reliefos/system.h>
#include <reliefos/net.h>
#include <errno.h>
#include <stdbool.h>
#include <systemd/sd-bus.h>
#include <sys/stat.h>
#include <time.h>

/** @brief Return monotonic microseconds, or -1 with errno set. */
static int64_t monotonic_usec(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return -1;
    return (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

/**
 * @brief Enable systemd's configured network time service and wait for synchronization.
 * @param timeout_ms Total wait budget; zero uses 15 seconds.
 * @param result Receives the synchronization status and, on success, wall time.
 * @return Zero on synchronization or -1 with errno set.
 */
int reliefos_time_ntp_sync(uint32_t timeout_ms, struct reliefos_time_sync *result)
{
    if (!result) { errno = EINVAL; return -1; }
    *result = (struct reliefos_time_sync){
        .timeout_ms = timeout_ms, .status = RELIEFOS_NET_STATUS_NTP_TIMEOUT,
    };
    int64_t start = monotonic_usec();
    if (start < 0) return -1;
    uint64_t budget = (uint64_t)(timeout_ms ? timeout_ms : 15000) * 1000;
    const char service[] = "org.freedesktop.timedate1";
    const char path[] = "/org/freedesktop/timedate1";
    sd_bus *bus = NULL;
    int status = sd_bus_open_system(&bus);
    if (status >= 0) status = sd_bus_set_method_call_timeout(bus, budget);
    if (status >= 0)
        status = sd_bus_call_method(bus, service, path, service, "SetNTP", NULL, NULL,
                                    "bb", 1, 0);
    while (status >= 0) {
        int64_t now = monotonic_usec();
        if (now < 0) { status = -errno; break; }
        if ((uint64_t)(now - start) >= budget) { status = -ETIMEDOUT; break; }
        status = sd_bus_set_method_call_timeout(bus, budget - (uint64_t)(now - start));
        int synchronized = 0;
        if (status >= 0)
            status = sd_bus_get_property_trivial(bus, service, path, service,
                                                 "NTPSynchronized", NULL, 'b', &synchronized);
        struct stat marker;
        if (status >= 0 &&
            (synchronized || (lstat("/run/systemd/timesync/synchronized", &marker) == 0 &&
                              S_ISREG(marker.st_mode)))) {
            struct timespec wall;
            if (clock_gettime(CLOCK_REALTIME, &wall) < 0) { status = -errno; break; }
            result->unix_seconds = wall.tv_sec;
            result->valid = 1;
            result->status = RELIEFOS_NET_STATUS_OK;
            break;
        }
        if (status < 0) break;
        struct timespec interval = {.tv_nsec = 50000000};
        if (nanosleep(&interval, NULL) < 0 && errno != EINTR) { status = -errno; break; }
    }
    sd_bus_unref(bus);
    if (status < 0) { errno = -status; return -1; }
    return 0;
}
