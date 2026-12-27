#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <sys/poll.h>
#include <unistd.h>
#include <reliefos/fs.h>
int fixture_open(const char *path, int flags, ...);
int fixture_openat(int dir, const char *path, int flags, ...);
long fixture_syscall(long number, ...);
int fixture_poll(struct pollfd *fds, nfds_t count, int timeout);
ssize_t fixture_read(int fd, void *buffer, size_t size);
int fixture_close(int fd);
int fixture_readdir(int fd, struct reliefos_dir_entry *entry);
int fixture_getpwuid_r(uid_t uid, struct passwd *record, char *buffer, size_t size,
                       struct passwd **result);
FILE *fixture_fopen(const char *path, const char *mode);
#define fopen fixture_fopen
#define open fixture_open
#define openat fixture_openat
#define syscall fixture_syscall
#define poll fixture_poll
#define read fixture_read
#define close fixture_close
#define getpwuid_r fixture_getpwuid_r
#define reliefos_readdir fixture_readdir
#include "../../userland/runtime/src/procsys.c"
#undef fopen
#undef open
#undef openat
#undef syscall
#undef poll
#undef read
#undef close
#undef getpwuid_r
#undef reliefos_readdir

#include <stdarg.h>

static unsigned cursor, offset, closes, handle_closes;
static int current_file, missing_status, pidfd_missing, exited_after_read, elevated;
static char task_state = 'R';
int fixture_open(const char *path, int flags, ...)
{
    (void)flags;
    offset = 0;
    if (!strcmp(path, "/proc")) { cursor = 0; return 0; }
    if (!strcmp(path, "/proc/42/stat")) { current_file = 1; return 1; }
    assert(!strcmp(path, "/proc/42/status"));
    current_file = 2;
    return missing_status ? -1 : 1;
}
int fixture_openat(int dir, const char *path, int flags, ...)
{
    (void)flags;
    if (dir == 0) { assert(!strcmp(path, "42")); return 2; }
    assert(dir == 2);
    if (!strcmp(path, "stat")) return fixture_open("/proc/42/stat", flags);
    assert(!strcmp(path, "status"));
    return fixture_open("/proc/42/status", flags);
}
long fixture_syscall(long number, ...)
{
    va_list args;
    va_start(args, number);
    assert(number == SYS_pidfd_open && va_arg(args, long) == 42L && va_arg(args, long) == 0L);
    va_end(args);
    if (pidfd_missing) { errno = ENOSYS; return -1; }
    return 7;
}
int fixture_poll(struct pollfd *fds, nfds_t count, int timeout)
{
    assert(count == 1 && timeout == 0 && fds->fd == 7 && fds->events == POLLIN);
    fds->revents = exited_after_read ? POLLIN | POLLHUP : 0;
    return !!fds->revents;
}
ssize_t fixture_read(int fd, void *buffer, size_t size)
{
    assert(fd == 1);
    char stat_text[256];
    snprintf(stat_text, sizeof(stat_text),
        "42 (test) %c 1 1 1 0 -1 0 0 0 0 0 17 3 0 0 20 0 1 0 123 4096 1\n", task_state);
    const char *text = current_file == 1 ? stat_text :
        elevated ? "Name:\ttest\nUid:\t1001\t0\t0\t0\nVmRSS:\t1234 kB\n" :
                   "Name:\ttest\nUid:\t1001\t1001\t1001\t1001\nVmRSS:\t1234 kB\n";
    size_t length = strlen(text) - offset;
    if (length > size) length = size;
    if (length > 7) length = 7;
    memcpy(buffer, text + offset, length); offset += length;
    return length;
}
int fixture_close(int fd)
{
    assert(fd == 0 || fd == 1 || fd == 2 || fd == 7);
    if (fd == 7) ++handle_closes;
    ++closes;
    return 0;
}
int fixture_readdir(int fd, struct reliefos_dir_entry *entry)
{
    assert(fd == 0);
    if (cursor++) return 0;
    strcpy(entry->name, "42");
    return 1;
}
int fixture_getpwuid_r(uid_t uid, struct passwd *record, char *buffer, size_t size,
                       struct passwd **result)
{
    assert(!missing_status && uid == 1001 && size >= 6);
    strcpy(buffer, "admin"); record->pw_name = buffer; *result = record;
    return 0;
}
static char perf_memory[] = "Cached: 123 kB\nMemFree: 456 kB\nMemTotal: 4096 kB\n";
static char perf_cpus[8192];
FILE *fixture_fopen(const char *path, const char *mode)
{
    assert(!strcmp(mode, "re"));
    if (!strcmp(path, "/proc/meminfo"))
        return fmemopen(perf_memory, strlen(perf_memory), "r");
    assert(!strcmp(path, "/proc/stat"));
    return fmemopen(perf_cpus, strlen(perf_cpus), "r");
}

static void perf_snapshot(void)
{
    size_t length = (size_t)snprintf(perf_cpus, sizeof(perf_cpus),
        "cpu  10 20 30 40 50 60 70 80 9 8\n");
    for (unsigned cpu = 0; cpu < RELIEFOS_PERF_MAX_CPUS; ++cpu) {
        length += (size_t)snprintf(perf_cpus + length, sizeof(perf_cpus) - length,
            "cpu%u 10 20 30 40 50 60 70 80 9 8\n", cpu);
    }
    struct reliefos_perf_info perf;
    assert(!reliefos_perf_info(&perf));
    assert(perf.total_memory_kib == 4096 && perf.free_memory_kib == 456);
    assert(perf.task_count == 1 && perf.running_tasks == 1 &&
           perf.ready_tasks == 0 && perf.sleeping_tasks == 0);
    assert(perf.busy_ticks == 270 && perf.idle_ticks == 90);
    assert(perf.cpu_count == RELIEFOS_PERF_MAX_CPUS && perf.online_cpu_count == perf.cpu_count);
    assert(perf.cpus[perf.cpu_count - 1].busy_ticks == 270 &&
           perf.cpus[perf.cpu_count - 1].idle_ticks == 90);
    task_state = 'S';
    assert(!reliefos_perf_info(&perf));
    assert(perf.task_count == 1 && perf.running_tasks == 0 &&
           perf.ready_tasks == 0 && perf.sleeping_tasks == 1);
    task_state = 'T';
    assert(!reliefos_perf_info(&perf));
    assert(perf.task_count == 1 && perf.running_tasks == 0 &&
           perf.ready_tasks == 0 && perf.sleeping_tasks == 0);
    task_state = 'R';
    strcpy(perf_cpus, "cpu 1 2 3 4\ncpu0 1 2 3 4\ncpu3 1 2 3 4\n");
    assert(!reliefos_perf_info(&perf) && perf.cpu_count == 4 && perf.online_cpu_count == 2);
    assert(perf.busy_ticks == 6 && perf.idle_ticks == 4 && !perf.cpus[1].online);
    strcpy(perf_cpus, "intr 5\n");
    assert(reliefos_perf_info(&perf) == -1 && errno == EIO);
    puts("PASS performance snapshot: named fields, all CPU states, full CPU capacity, sparse CPUs, invalid statistics");
}

int main(void)
{
    struct reliefos_task_info task;
    assert(reliefos_task_snapshot(&task, 1, NULL) == 1);
    assert(task.cpu_ticks == 20 && task.state == 1 && task.parent_pid == 1 && task.pid == 42 && task.uid == 1001 && task.memory_kib == 1234);
    assert(!strcmp(task.username, "admin") && closes == 3);
    assert(task.flags == 0);
    missing_status = 1;
    assert(reliefos_task_snapshot(&task, 1, NULL) == 1);
    assert(task.uid == UINT32_MAX && task.memory_kib == 0 && closes == 5);
    missing_status = 0;
    int fd = -1;
    assert(reliefos_task_snapshot_pidfds(&task, &fd, 1, NULL) == 1);
    assert(fd == 7 && task.pid == 42 && task.uid == 1001 && handle_closes == 0);
    assert(fixture_close(fd) == 0);
    elevated = 1;
    assert(reliefos_task_snapshot(&task, 1, NULL) == 1);
    assert(task.uid == 1001 && task.flags == RELIEFOS_TASK_SNAPSHOT_FLAG_ELEVATED_ADMIN);
    exited_after_read = 1;
    assert(reliefos_task_snapshot_pidfds(&task, &fd, 1, NULL) == 0);
    assert(handle_closes == 2);
    pidfd_missing = 1;
    assert(reliefos_task_snapshot_pidfds(&task, &fd, 1, NULL) == 1);
    assert(fd == -1 && task.pid == 42 && handle_closes == 2);
    perf_snapshot();
    puts("PASS task snapshot: metadata, pidfd ownership, discarded stale row and old-kernel fallback");
}
