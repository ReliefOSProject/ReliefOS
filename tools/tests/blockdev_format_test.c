/* SPDX-License-Identifier: Apache-2.0 */
/* Real formatting on exclusively owned sparse files, with Linux geometry. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <reliefos/blockdev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static ino_t owned_inode;
static dev_t owned_device;
static int fail_sync;
static unsigned sync_calls;
static size_t short_write;
static uint64_t write_calls, write_bytes;

int __real_fsync(int fd);
ssize_t __real_write(int fd, const void *buffer, size_t length);

static int owned_file(int fd)
{
    struct stat st;
    return !fstat(fd, &st) && S_ISREG(st.st_mode) &&
        st.st_ino == owned_inode && st.st_dev == owned_device;
}

int __wrap_ioctl(int fd, unsigned long request, void *argument)
{
    assert(owned_file(fd));
    struct stat st;
    assert(!fstat(fd, &st));
    if (request == BLKGETSIZE64) *(uint64_t *)argument = (uint64_t)st.st_size;
    else if (request == BLKSSZGET) *(int *)argument = 512;
    else if (request == BLKROGET) *(int *)argument = 0;
    else { errno = ENOTTY; return -1; }
    return 0;
}

int __wrap_fsync(int fd)
{
    assert(owned_file(fd));
    ++sync_calls;
    if (fail_sync) { errno = EIO; return -1; }
    return __real_fsync(fd);
}

ssize_t __wrap_write(int fd, const void *buffer, size_t length)
{
    if (!owned_file(fd)) return __real_write(fd, buffer, length);
    if (short_write && length > short_write) length = short_write;
    ssize_t result = __real_write(fd, buffer, length);
    ++write_calls;
    if (result > 0) write_bytes += (uint64_t)result;
    return result;
}

int main(int argc, char **argv)
{
    assert(argc == 4 || argc == 5);
    unsigned filesystem = (unsigned)strtoul(argv[1], NULL, 10);
    uint64_t size = strtoull(argv[2], NULL, 10) * 1024u * 1024u;
    if (argc == 5) {
        fail_sync = argv[4][0] == 'f';
        if (argv[4][0] == 's') short_write = 4096;
    }
    int fd = open(argv[3], O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(fd >= 0 && !ftruncate(fd, (off_t)size));
    struct stat st;
    assert(!fstat(fd, &st));
    owned_inode = st.st_ino;
    owned_device = st.st_dev;
    assert(!close(fd));
    struct timespec start, end;
    assert(!clock_gettime(CLOCK_MONOTONIC, &start));
    int long_label = argc == 5 && argv[4][0] == 'l';
    int result = reliefos_block_format(argv[3], filesystem,
                                       long_label ? "12345678901234567" : "FORMATTEST");
    assert(!clock_gettime(CLOCK_MONOTONIC, &end));
    if (fail_sync) {
        assert(result == -EIO && sync_calls);
    } else {
        assert(!result);
        uint32_t found;
        assert(!reliefos_block_probe_filesystem(argv[3], &found));
        assert(found == filesystem);
        if (long_label) {
            char label[16];
            fd = open(argv[3], O_RDONLY);
            assert(fd >= 0);
            assert(pread(fd, label, sizeof(label), 1024 + 120) == sizeof(label));
            assert(!memcmp(label, "1234567890123456", sizeof(label)));
            assert(!close(fd));
        }
    }
    assert(!stat(argv[3], &st));
    double elapsed = end.tv_sec - start.tv_sec + (end.tv_nsec - start.tv_nsec) / 1e9;
    printf("FORMAT_RESULT {\"filesystem\":%u,\"size_mib\":%llu,\"elapsed_seconds\":%.6f,"
           "\"allocated_bytes\":%llu,\"write_calls\":%llu,\"write_bytes\":%llu,\"sync_calls\":%u}\n",
           filesystem, (unsigned long long)(size / 1024 / 1024), elapsed,
           (unsigned long long)st.st_blocks * 512, (unsigned long long)write_calls,
           (unsigned long long)write_bytes, sync_calls);
    return 0;
}
