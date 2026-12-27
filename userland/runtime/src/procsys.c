/* procfs-backed ReliefOS system and task queries. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <reliefos/fs.h>
#include <reliefos/syscall.h>
#include <reliefos/system.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static void ps_copy(char *dst, uint32_t capacity, const char *src)
{
    uint32_t i = 0;
    if (!dst || !capacity) return;
    while (src && src[i] && i + 1u < capacity) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int ps_read_file_at(int dir, const char *path, char *buffer, uint32_t capacity)
{
    int fd = dir == AT_FDCWD ? open(path, O_RDONLY | O_CLOEXEC) :
                              openat(dir, path, O_RDONLY | O_CLOEXEC);
    uint32_t len = 0;
    if (fd < 0) return -1;
    buffer[0] = 0;
    while (len + 1u < capacity) {
        long got = read(fd, buffer + len, capacity - len - 1u);
        if (got < 0) { close(fd); return -1; }
        if (!got) break;
        len += (uint32_t)got;
    }
    close(fd);
    buffer[len] = 0;
    return 0;
}

static int ps_read_file(const char *path, char *buffer, uint32_t capacity)
{
    return ps_read_file_at(AT_FDCWD, path, buffer, capacity);
}

static uint64_t ps_parse_number(const char *text, uint32_t *position)
{
    uint64_t value = 0;
    if (!text || !position) return 0;
    while (text[*position] == ' ' || text[*position] == '\t') ++(*position);
    while (text[*position] >= '0' && text[*position] <= '9') {
        value = value * 10u + (uint64_t)(text[*position] - '0');
        ++(*position);
    }
    return value;
}

int reliefos_system_info(struct reliefos_system_info *info)
{
    struct utsname uts;
    if (!info) return -1;
    memset(info, 0, sizeof(*info));
    if (uname(&uts) == 0) {
        ps_copy(info->kernel_name, sizeof(info->kernel_name), uts.sysname);
        ps_copy(info->kernel_version, sizeof(info->kernel_version), uts.release);
        ps_copy(info->architecture, sizeof(info->architecture), uts.machine);
    }
    info->version_major = 4;
    info->version_minor = 0;
    info->version_patch = 0;
    info->copyright_year = 2026;
    return 0;
}

static int ps_parse_stat(int dir, const char *path, struct reliefos_task_info *task);

static uint32_t ps_count_proc_tasks(struct reliefos_perf_info *info)
{
    int fd = open("/proc", RELIEFOS_O_RDONLY, 0);
    struct reliefos_dir_entry entry;
    uint32_t count = 0;
    if (fd < 0) return 0;
    while (reliefos_readdir(fd, &entry) > 0) {
        uint32_t position = 0;
        uint64_t pid = ps_parse_number(entry.name, &position);
        if (!pid || pid > INT_MAX || entry.name[position]) continue;
        ++count;
        char path[64];
        struct reliefos_task_info task;
        snprintf(path, sizeof(path), "/proc/%u/stat", (unsigned)pid);
        if (ps_parse_stat(AT_FDCWD, path, &task) != 0) continue;
        info->running_tasks += task.state == 1;
        info->ready_tasks += task.state == 0;
        info->sleeping_tasks += task.state == 2;
    }
    close(fd);
    return count;
}

/* /proc/stat reports USER_HZ counters. Guest time is already included in
 * user/nice, while iowait belongs to the non-busy portion of the sample. */
static void ps_cpu_ticks(const char *line, uint32_t position,
                          uint64_t *busy, uint64_t *idle)
{
    uint64_t ticks[8];
    for (unsigned i = 0; i < 8; ++i) ticks[i] = ps_parse_number(line, &position);
    *busy = ticks[0] + ticks[1] + ticks[2] + ticks[5] + ticks[6] + ticks[7];
    *idle = ticks[3] + ticks[4];
}

int reliefos_perf_info(struct reliefos_perf_info *info)
{
    char line[512];
    if (!info) { errno = EINVAL; return -1; }
    memset(info, 0, sizeof(*info));
    info->uptime_ms = reliefos_uptime_ms();
    FILE *file = fopen("/proc/meminfo", "re");
    if (!file) return -1;
    while (fgets(line, sizeof(line), file)) {
        uint32_t position;
        if (!strncmp(line, "MemTotal:", 9)) {
            position = 9;
            info->total_memory_kib = ps_parse_number(line, &position);
        } else if (!strncmp(line, "MemFree:", 8)) {
            position = 8;
            info->free_memory_kib = ps_parse_number(line, &position);
        }
    }
    int error = ferror(file) ? (errno ? errno : EIO) : 0;
    fclose(file);
    if (error) { errno = error; return -1; }
    if (!info->total_memory_kib) { errno = EIO; return -1; }

    file = fopen("/proc/stat", "re");
    if (!file) return -1;
    int aggregate = 0;
    while (fgets(line, sizeof(line), file)) {
        if (strncmp(line, "cpu", 3)) continue;
        uint32_t position = 3;
        if (line[position] == ' ' || line[position] == '\t') {
            ps_cpu_ticks(line, position, &info->busy_ticks, &info->idle_ticks);
            aggregate = 1;
        } else if (line[position] >= '0' && line[position] <= '9') {
            uint64_t cpu = ps_parse_number(line, &position);
            if (cpu >= RELIEFOS_PERF_MAX_CPUS ||
                (line[position] != ' ' && line[position] != '\t')) continue;
            ps_cpu_ticks(line, position, &info->cpus[cpu].busy_ticks,
                         &info->cpus[cpu].idle_ticks);
            if (!info->cpus[cpu].online) ++info->online_cpu_count;
            info->cpus[cpu].online = 1;
            if (cpu + 1 > info->cpu_count) info->cpu_count = (uint32_t)cpu + 1;
        }
    }
    error = ferror(file) ? (errno ? errno : EIO) : 0;
    fclose(file);
    if (error) { errno = error; return -1; }
    if (!aggregate) { errno = EIO; return -1; }
    if (!info->cpu_count) {
        info->cpu_count = info->online_cpu_count = 1;
        info->cpus[0].busy_ticks = info->busy_ticks;
        info->cpus[0].idle_ticks = info->idle_ticks;
        info->cpus[0].online = 1;
    }
    info->task_count = ps_count_proc_tasks(info);
    return 0;
}

int reliefos_time_info(struct reliefos_time_info *info)
{
    struct timeval tv;
    struct tm calendar;
    if (!info) { errno = EINVAL; return -1; }
    memset(info, 0, sizeof(*info));
    info->uptime_ms = reliefos_uptime_ms();
    if (gettimeofday(&tv, 0) < 0) return -1;
    if (tv.tv_sec < 0) { errno = EOVERFLOW; return -1; }
    if (!gmtime_r(&tv.tv_sec, &calendar)) return -1;
    info->unix_seconds = (uint64_t)tv.tv_sec;
    info->year = (uint32_t)calendar.tm_year + 1900u;
    info->month = (uint32_t)calendar.tm_mon + 1u;
    info->day = (uint32_t)calendar.tm_mday;
    info->hour = (uint32_t)calendar.tm_hour;
    info->minute = (uint32_t)calendar.tm_min;
    info->second = (uint32_t)calendar.tm_sec;
    info->valid = 1;
    return 0;
}

int reliefos_machine_identity(struct reliefos_machine_identity *identity)
{
    char id[40];
    if (!identity) { errno = EINVAL; return -1; }
    memset(identity, 0, sizeof(*identity));
    identity->version = 1;
    ps_copy(identity->source, sizeof(identity->source), "sysfs-dmi");
    if (ps_read_file("/sys/class/dmi/id/product_uuid", id, sizeof(id)) < 0) return -1;
    id[strcspn(id, "\r\n")] = 0;
    if (strlen(id) != 36) { errno = EIO; return -1; }
    ps_copy(identity->platform_uuid, sizeof(identity->platform_uuid), id);
    identity->flags |= RELIEFOS_MACHINE_IDENTITY_FLAG_PLATFORM_UUID;
    return 0;
}

/* Linux stat's comm may contain spaces and closing parentheses. The final
 * closing parenthesis delimits it; token positions after state are fixed. */
static int ps_parse_stat(int dir, const char *path, struct reliefos_task_info *task)
{
    char text[1024];
    uint32_t pos = 0;
    if (ps_read_file_at(dir, path, text, sizeof(text)) < 0) return -1;
    const char *start = strchr(text, '('), *end = strrchr(text, ')');
    if (!start || !end || end <= start || end[1] != ' ' || !end[2] || end[3] != ' ') return -1;
    memset(task, 0, sizeof(*task));
    task->uid = UINT32_MAX; /* status may disappear during process exit */
    task->pid = (uint32_t)ps_parse_number(text, &pos);
    size_t len = (size_t)(end - start - 1);
    if (len >= sizeof(task->name)) len = sizeof(task->name) - 1;
    memcpy(task->name, start + 1, len);
    task->state = end[2] == 'Z' || end[2] == 'X' ? 3 :
                  end[2] == 'T' || end[2] == 't' ? 4 : end[2] == 'R' ? 1 : 2;
    pos = (uint32_t)(end + 4 - text);
    for (unsigned field = 4; field <= 15; ++field) {
        while (text[pos] == ' ') ++pos;
        if (!text[pos] || text[pos] == '\n') return -1;
        uint32_t number = pos;
        if (field == 4) task->parent_pid = (uint32_t)ps_parse_number(text, &number);
        if (field == 14 || field == 15) task->cpu_ticks += ps_parse_number(text, &number);
        while (text[pos] && text[pos] != ' ' && text[pos] != '\n') ++pos;
    }
    task->kind = 1;
    return 0;
}

static void ps_read_task_status(int dir, const char *path, struct reliefos_task_info *task)
{
    char status[4096], password_buffer[1024];
    struct passwd record, *account = NULL;
    if (ps_read_file_at(dir, path, status, sizeof(status)) == 0) {
        const char *value = strstr(status, "\nVmRSS:\t");
        if (value) { uint32_t pos = 8; task->memory_kib = (uint32_t)ps_parse_number(value, &pos); }
        value = strstr(status, "\nUid:\t");
        unsigned real_uid, effective_uid;
        if (value && sscanf(value + 6, "%u%u", &real_uid, &effective_uid) == 2) {
            task->uid = real_uid;
            if (real_uid != 0 && effective_uid == 0)
                task->flags |= RELIEFOS_TASK_SNAPSHOT_FLAG_ELEVATED_ADMIN;
        }
        value = strstr(status, "\nKthread:\t1\n");
        if (value) task->kind = 0;
    }
    if (task->uid != UINT32_MAX && getpwuid_r(task->uid, &record, password_buffer,
                   sizeof(password_buffer), &account) == 0 && account && account->pw_name)
        ps_copy(task->username, sizeof(task->username), account->pw_name);
}

static int ps_task_snapshot(struct reliefos_task_info *tasks, int *pidfds,
                            uint32_t capacity, uint64_t *tick)
{
    int fd;
    struct reliefos_dir_entry entry;
    uint32_t count = 0;
    if (tick) *tick = reliefos_uptime_ms();
    if (!tasks || !capacity) return 0;
    fd = open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    int pidfds_supported = pidfds != NULL;
    while (count < capacity && reliefos_readdir(fd, &entry) > 0) {
        if (entry.name[0] < '0' || entry.name[0] > '9') continue;
        uint32_t pos = 0;
        uint64_t pid = ps_parse_number(entry.name, &pos);
        if (entry.name[pos] || !pid || pid > INT_MAX) continue;
        if (!pidfds) {
            char path[RELIEFOS_FS_PATH_LEN];
            snprintf(path, sizeof(path), "/proc/%u/stat", (unsigned)pid);
            if (ps_parse_stat(AT_FDCWD, path, &tasks[count]) != 0) continue;
            snprintf(path, sizeof(path), "/proc/%u/status", (unsigned)pid);
            ps_read_task_status(AT_FDCWD, path, &tasks[count]);
            ++count;
            continue;
        }
        int handle = pidfds_supported ? (int)syscall(SYS_pidfd_open, (long)pid, 0L) : -1;
        if (handle < 0 && pidfds_supported && errno == ENOSYS) pidfds_supported = 0;
        /* Bind the directory after opening the handle and check its liveness
         * after the last metadata read. A stale pidfd is always readable,
         * including after reap, so a recycled /proc/PID cannot be paired
         * with the old handle. Paths within the row use the pinned directory. */
        int dir = openat(fd, entry.name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir < 0 || ps_parse_stat(dir, "stat", &tasks[count]) != 0 || tasks[count].pid != pid) {
            if (dir >= 0) close(dir);
            if (handle >= 0) close(handle);
            continue;
        }
        ps_read_task_status(dir, "status", &tasks[count]);
        close(dir);
        if (handle >= 0) {
            struct pollfd check = {handle, POLLIN, 0};
            int ready;
            do { ready = poll(&check, 1, 0); } while (ready < 0 && errno == EINTR);
            if (ready != 0) {
                close(handle);
                if (ready > 0 && tasks[count].state != 3) continue;
                handle = -1;
            }
        }
        pidfds[count++] = handle;
    }
    close(fd);
    return (int)count;
}

int reliefos_task_snapshot(struct reliefos_task_info *tasks, uint32_t capacity,
                         uint64_t *tick)
{
    return ps_task_snapshot(tasks, NULL, capacity, tick);
}

int reliefos_task_snapshot_pidfds(struct reliefos_task_info *tasks, int *pidfds,
                                 uint32_t capacity, uint64_t *tick)
{
    if (!pidfds && tasks && capacity) { errno = EINVAL; return -1; }
    return ps_task_snapshot(tasks, pidfds, capacity, tick);
}

unsigned long reliefos_uptime_ms(void)
{
    struct timespec ts;
    if (clock_gettime(1, &ts) < 0) return 0;
    return (unsigned long)((uint64_t)ts.tv_sec * 1000ULL +
                           (uint64_t)ts.tv_nsec / 1000000ULL);
}

int reliefos_task_affinity_get(uint32_t pid, uint64_t *mask)
{
    return sched_getaffinity((pid_t)pid, sizeof(*mask), (cpu_set_t *)mask);
}

int reliefos_task_affinity_set(uint32_t pid, uint64_t mask)
{
    return sched_setaffinity((pid_t)pid, sizeof(mask), (const cpu_set_t *)&mask);
}

int reliefos_task_kill(uint32_t pid)
{
    return kill((pid_t)pid, SIGTERM);
}
