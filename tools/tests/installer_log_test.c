#define _GNU_SOURCE
#include "installer_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int stall;
ssize_t __real_pread(int, void *, size_t, off_t);
ssize_t __wrap_pread(int fd, void *buffer, size_t count, off_t offset)
{
    if (stall) for (;;) pause();
    return __real_pread(fd, buffer, count, offset);
}
/* Fortified builds route a dynamic-sized read through this libc entry. */
ssize_t __real___pread_chk(int, void *, size_t, off_t, size_t);
ssize_t __wrap___pread_chk(int fd, void *buffer, size_t count, off_t offset, size_t size)
{
    if (stall) for (;;) pause();
    return __real___pread_chk(fd, buffer, count, offset, size);
}

static void receive(struct installer_log_reader *reader)
{
    for (int i = 0; i < 500; ++i) {
        int result = installer_log_reader_step(reader);
        assert(result >= 0);
        if (result == 1) return;
        usleep(1000);
    }
    assert(!"reader did not finish");
}

int main(int argc, char **argv)
{
    assert(argc == 2 && chdir(argv[1]) == 0);
    struct installer_log_reader reader;
    installer_log_reader_init(&reader);
    assert(installer_log_reader_start(&reader, "missing") == 0);
    receive(&reader);
    assert(strstr(reader.text, "No installer log yet"));
    assert(mkfifo("fifo", 0600) == 0);
    installer_log_read("fifo", reader.text, sizeof(reader.text));
    assert(strstr(reader.text, "Cannot read installer log"));
    FILE *stream = fopen("log", "w");
    assert(stream);
    for (int i = 0; i < 1000; ++i) fprintf(stream, "安装ログ line %04d\n", i);
    fclose(stream);
    assert(symlink("log", "link") == 0);
    installer_log_read("link", reader.text, sizeof(reader.text));
    assert(!strstr(reader.text, "line 0999"));
    installer_log_reader_init(&reader);
    assert(installer_log_reader_start(&reader, "log") == 0);
    receive(&reader);
    assert(strlen(reader.text) < INSTALLER_LOG_CAPACITY);
    assert(strncmp(reader.text, "安装ログ line ", strlen("安装ログ line ")) == 0);
    assert(strstr(reader.text, "line 0999\n"));
    assert(!strstr(reader.text, "line 0000\n"));
    stream = fopen("log", "a");
    assert(stream); fputs("latest line\n", stream); fclose(stream);
    reader.refreshed = 0;
    assert(installer_log_reader_start(&reader, "log") == 0);
    pid_t child = reader.pid;
    assert(installer_log_reader_start(&reader, "log") == 0 && reader.pid == child);
    receive(&reader);
    assert(strstr(reader.text, "latest line\n"));

    stall = 1;
    reader.refreshed = 0;
    assert(installer_log_reader_start(&reader, "log") == 0);
    usleep(20000);
    reader.started = 1; /* Deterministically expire the monotonic deadline. */
    int timeout = installer_log_reader_step(&reader);
    assert(timeout == -ETIMEDOUT);
    for (int i = 0; reader.pid && i < 100; ++i) {
        installer_log_reader_step(&reader); usleep(1000);
    }
    assert(!reader.pid && reader.fd == -1);
    stall = 0;
    reader.refreshed = 0;
    assert(installer_log_reader_start(&reader, "log") == 0);
    receive(&reader);
    assert(strstr(reader.text, "latest line\n"));
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    puts("PASS installer log: bounded UTF-8 tail, refresh, unsafe files and timed-out reader cleanup");
}
