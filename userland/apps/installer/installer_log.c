#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "installer_log.h"
#include <errno.h>
#include <fcntl.h>
#include <libintl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return 0;
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

static void write_result(int fd, const char *message, size_t size)
{
    while (size) {
        ssize_t written = write(fd, message, size);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) break;
        message += written;
        size -= (size_t)written;
    }
}

void installer_log_result(int result, int diagnostic_fd)
{
    char message[160];
    int size = snprintf(message, sizeof(message), "%s[installer] transaction result=%d success=%d\n",
        result == 0 ? "[installer.elf] installation completed successfully\n" : "",
        result, result == 0);
    if (size < 0 || (size_t)size >= sizeof(message)) return;
    int log = open(INSTALLER_LOG_PATH,
                   O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (log >= 0) {
        struct stat info;
        if (fstat(log, &info) == 0 && S_ISREG(info.st_mode))
            write_result(log, message, (size_t)size);
        close(log);
    }
    if (diagnostic_fd >= 0) write_result(diagnostic_fd, message, (size_t)size);
}

void installer_log_read(const char *path, char *text, size_t capacity)
{
    if (!capacity) return;
    text[0] = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat status;
    if (fd < 0) {
        snprintf(text, capacity, "%s", errno == ENOENT
            ? gettext("No installer log yet.") : strerror(errno));
        return;
    }
    if (fstat(fd, &status) < 0 || !S_ISREG(status.st_mode)) {
        close(fd);
        snprintf(text, capacity, "%s", gettext("Cannot read installer log"));
        return;
    }
    off_t start = status.st_size > (off_t)(capacity - 1) ? status.st_size - (off_t)(capacity - 1) : 0;
    size_t used = 0;
    while (used < capacity - 1) {
        ssize_t count = pread(fd, text + used, capacity - 1 - used, start + used);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            snprintf(text, capacity, "%s: %s", gettext("Cannot read installer log"), strerror(errno));
            close(fd);
            return;
        }
        if (!count) break;
        used += (size_t)count;
    }
    text[used] = 0;
    close(fd);
    if (start) {
        char *line = strchr(text, '\n');
        if (line) memmove(text, line + 1, strlen(line + 1) + 1);
        else {
            size_t partial = 0;
            while (((unsigned char)text[partial] & 0xc0) == 0x80) ++partial;
            if (partial) memmove(text, text + partial, strlen(text + partial) + 1);
        }
    }
}

void installer_log_reader_init(struct installer_log_reader *reader)
{
    memset(reader, 0, sizeof(*reader));
    reader->fd = -1;
}

void installer_log_reader_stop(struct installer_log_reader *reader)
{
    if (reader->fd >= 0) close(reader->fd);
    reader->fd = -1;
    reader->eof = reader->stopped = 1;
    if (reader->pid > 0) {
        (void)kill(reader->pid, SIGKILL);
        pid_t result = waitpid(reader->pid, NULL, WNOHANG);
        if (result == reader->pid || (result < 0 && errno == ECHILD)) reader->pid = 0;
    }
}

static void drain_snapshot(struct installer_log_reader *reader)
{
    while (reader->fd >= 0 && !reader->eof && reader->used < sizeof(reader->incoming) - 1) {
        ssize_t count = read(reader->fd, reader->incoming + reader->used,
            sizeof(reader->incoming) - 1 - reader->used);
        if (count > 0) { reader->used += (size_t)count; continue; }
        if (count < 0 && errno == EINTR) continue;
        if (!count || (errno != EAGAIN && errno != EWOULDBLOCK)) reader->eof = 1;
        break;
    }
    if (reader->used == sizeof(reader->incoming) - 1) reader->eof = 1;
}

int installer_log_reader_step(struct installer_log_reader *reader)
{
    if (reader->pid <= 0) return 0;
    drain_snapshot(reader);
    int status = 0;
    pid_t result = waitpid(reader->pid, &status, WNOHANG);
    if (result == reader->pid || (result < 0 && errno == ECHILD)) {
        /* The child may have filled the pipe between the first drain and
         * waitpid. After exit there can be no later writes, so drain again
         * before publishing a complete snapshot. */
        drain_snapshot(reader);
        int update = !reader->stopped && result > 0 && WIFEXITED(status) && !WEXITSTATUS(status);
        if (update) {
            reader->incoming[reader->used] = 0;
            memcpy(reader->text, reader->incoming, reader->used + 1);
        }
        if (reader->fd >= 0) close(reader->fd);
        reader->fd = -1;
        reader->pid = 0;
        return update ? 1 : 0;
    }
    uint64_t now = now_ms();
    if (!reader->stopped && (now < reader->started || now - reader->started >= 1000)) {
        installer_log_reader_stop(reader);
        return -ETIMEDOUT;
    }
    return 0;
}

int installer_log_reader_start(struct installer_log_reader *reader, const char *path)
{
    uint64_t now = now_ms();
    if (reader->pid > 0 || (reader->refreshed && now >= reader->refreshed &&
        now - reader->refreshed < 1000)) return 0;
    reader->refreshed = now;
    int descriptors[2];
    if (pipe(descriptors) < 0) return -errno;
    if (fcntl(descriptors[0], F_SETFL, O_NONBLOCK) < 0 ||
        fcntl(descriptors[0], F_SETFD, FD_CLOEXEC) < 0 ||
        fcntl(descriptors[1], F_SETFD, FD_CLOEXEC) < 0) {
        int error = errno;
        close(descriptors[0]); close(descriptors[1]); return -error;
    }
    pid_t child = fork();
    if (child < 0) {
        int error = errno;
        close(descriptors[0]); close(descriptors[1]); return -error;
    }
    if (!child) {
        close(descriptors[0]);
        signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL); signal(SIGHUP, SIG_DFL);
        signal(SIGPIPE, SIG_IGN);
        char text[INSTALLER_LOG_CAPACITY];
        installer_log_read(path, text, sizeof(text));
        size_t used = 0, length = strlen(text);
        while (used < length) {
            ssize_t count = write(descriptors[1], text + used, length - used);
            if (count > 0) used += (size_t)count;
            else if (count < 0 && errno == EINTR) continue;
            else break;
        }
        close(descriptors[1]);
        _exit(used == length ? 0 : 1);
    }
    close(descriptors[1]);
    reader->pid = child;
    reader->fd = descriptors[0];
    reader->eof = reader->stopped = 0;
    reader->used = 0;
    reader->started = now;
    return 0;
}
