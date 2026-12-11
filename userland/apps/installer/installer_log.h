#ifndef RELIEFOS_INSTALLER_LOG_H
#define RELIEFOS_INSTALLER_LOG_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define INSTALLER_LOG_PATH "/var/log/installer.log"
#define INSTALLER_LOG_CAPACITY 8192

/* A bounded tail snapshot, read by a disposable child rather than the UI. */
struct installer_log_reader {
    pid_t pid;
    int fd, eof, stopped;
    size_t used;
    uint64_t started, refreshed;
    char incoming[INSTALLER_LOG_CAPACITY], text[INSTALLER_LOG_CAPACITY];
};

void installer_log_read(const char *path, char *text, size_t capacity);
/* Record the result accepted by the frontend. A negative fd omits service output. */
void installer_log_result(int result, int diagnostic_fd);
void installer_log_reader_init(struct installer_log_reader *reader);
/* Start at most one read per second. Returns zero or negative errno. */
int installer_log_reader_start(struct installer_log_reader *reader, const char *path);
/* Nonblocking pump: 1 means new text, 0 means no update, negative errno on failure. */
int installer_log_reader_step(struct installer_log_reader *reader);
/* Cancel without waiting on a stuck filesystem; pump again to reap if necessary. */
void installer_log_reader_stop(struct installer_log_reader *reader);

#ifdef __cplusplus
}
#endif
#endif
