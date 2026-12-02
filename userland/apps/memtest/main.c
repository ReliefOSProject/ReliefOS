#include <errno.h>
#include <fcntl.h>
#include <libintl.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define STRESS_COUNT 96
#define T(text) gettext(text)

static int fail(const char *step)
{
    fprintf(stderr, T("memtest: FAIL %s"), step);
    if (errno) fprintf(stderr, ": %s", strerror(errno));
    fputc('\n', stderr);
    return 1;
}

static void fill_pattern(unsigned char *data, size_t length, unsigned int seed)
{
    for (size_t i = 0; i < length; ++i) data[i] = (unsigned char)(seed + i * 13);
}

static int check_pattern(const unsigned char *data, size_t length, unsigned int seed)
{
    for (size_t i = 0; i < length; ++i)
        if (data[i] != (unsigned char)(seed + i * 13)) return -1;
    return 0;
}

static int run_heap_stress(void)
{
    unsigned char *blocks[STRESS_COUNT] = {0};
    size_t sizes[STRESS_COUNT];
    int result = 1;

    for (size_t i = 0; i < STRESS_COUNT; ++i) {
        sizes[i] = (i * 37 % 701) + 1;
        blocks[i] = malloc(sizes[i]);
        if (!blocks[i]) goto done;
        fill_pattern(blocks[i], sizes[i], (unsigned int)i + 1);
    }
    for (size_t i = 0; i < STRESS_COUNT; ++i)
        if (check_pattern(blocks[i], sizes[i], (unsigned int)i + 1)) {
            errno = 0;
            goto done;
        }
    for (size_t i = 1; i < STRESS_COUNT; i += 2) {
        free(blocks[i]);
        sizes[i] = (i * 19 % 257) + 8;
        blocks[i] = malloc(sizes[i]);
        if (!blocks[i]) goto done;
        fill_pattern(blocks[i], sizes[i], (unsigned int)i + 101);
    }
    for (size_t i = 0; i < STRESS_COUNT; ++i) {
        unsigned int seed = (unsigned int)i + ((i & 1) ? 101 : 1);
        if (check_pattern(blocks[i], sizes[i], seed)) {
            errno = 0;
            goto done;
        }
    }
    result = 0;
done:
    for (size_t i = 0; i < STRESS_COUNT; ++i) free(blocks[i]);
    return result;
}

static int run_realloc(void)
{
    unsigned char *data = calloc(64, 32);
    if (!data) return 1;
    for (size_t i = 0; i < 2048; ++i) {
        if (data[i]) {
            errno = 0;
            free(data);
            return 1;
        }
    }
    fill_pattern(data, 2048, 11);
    unsigned char *resized = realloc(data, 4096);
    if (!resized) {
        free(data);
        return 1;
    }
    if (check_pattern(resized, 2048, 11)) {
        errno = 0;
        free(resized);
        return 1;
    }
    data = realloc(resized, 128);
    if (!data) {
        free(resized);
        return 1;
    }
    int result = check_pattern(data, 128, 11);
    if (result) errno = 0;
    free(data);
    return result;
}

static int unmapped_write_fails(const void *address)
{
    int descriptors[2];
    if (pipe(descriptors) < 0) return 0;
    errno = 0;
    ssize_t result = write(descriptors[1], address, 1);
    int error = errno;
    close(descriptors[0]);
    close(descriptors[1]);
    return result == -1 && error == EFAULT;
}

static int run_anonymous_mapping(size_t page)
{
    const char *failure = NULL;
    int error = 0;
    unsigned char *mapping = mmap(NULL, page * 3, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) return fail(T("mmap"));
    fill_pattern(mapping, page, 3);
    fill_pattern(mapping + page * 2, page, 13);
    if (munmap(mapping + page, page) < 0) {
        error = errno;
        munmap(mapping, page * 3);
        errno = error;
        return fail(T("munmap middle"));
    }
    if (check_pattern(mapping, page, 3) || check_pattern(mapping + page * 2, page, 13))
        failure = T("partial mapping contents");
    else if (!unmapped_write_fails(mapping + page))
        failure = T("unmapped middle access");
    if (munmap(mapping, page) < 0 && !failure) {
        failure = T("munmap remaining pages");
        error = errno;
    }
    if (munmap(mapping + page * 2, page) < 0 && !failure) {
        failure = T("munmap remaining pages");
        error = errno;
    }
    if (!failure && !unmapped_write_fails(mapping)) failure = T("unmapped access");
    if (failure) {
        errno = error;
        return fail(failure);
    }
    return 0;
}

static int run_file_mapping(size_t page)
{
    const char *tmpdir = getenv("TMPDIR");
    if (!tmpdir || !*tmpdir) tmpdir = "/tmp";
    size_t path_length = strlen(tmpdir) + sizeof("/reliefos-memtest-XXXXXX");
    char *path = malloc(path_length);
    if (!path) return fail(T("temporary file path"));
    snprintf(path, path_length, "%s/reliefos-memtest-XXXXXX", tmpdir);
    int fd = mkstemp(path);
    if (fd < 0) {
        int error = errno;
        free(path);
        errno = error;
        return fail(T("temporary file"));
    }
    if (unlink(path) < 0) {
        int error = errno;
        free(path);
        close(fd);
        errno = error;
        return fail(T("unlink temporary file"));
    }
    free(path);
    static const char content[] = "ReliefOS memory mapping test";
    ssize_t written = write(fd, content, sizeof(content));
    if (written != (ssize_t)sizeof(content)) {
        int error = written < 0 ? errno : EIO;
        close(fd);
        errno = error;
        return fail(T("write temporary file"));
    }
    struct stat st;
    int stat_result = fstat(fd, &st);
    if (stat_result < 0 || !S_ISREG(st.st_mode) || st.st_size != (off_t)sizeof(content)) {
        int error = stat_result < 0 ? errno : 0;
        close(fd);
        errno = error;
        return fail(T("file stat"));
    }
    errno = 0;
    void *unaligned = mmap(NULL, page, PROT_READ, MAP_PRIVATE, fd, 1);
    if (unaligned != MAP_FAILED) {
        munmap(unaligned, page);
        close(fd);
        errno = 0;
        return fail(T("unaligned mapping accepted"));
    }
    if (errno != EINVAL) {
        int error = errno;
        close(fd);
        errno = error;
        return fail(T("unaligned mapping errno"));
    }
    unsigned char *mapping = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    if (mapping == MAP_FAILED) {
        int error = errno;
        close(fd);
        errno = error;
        return fail(T("private file mapping"));
    }
    int mismatch = memcmp(mapping, content, sizeof(content));
    for (size_t i = sizeof(content); i < page; ++i) mismatch |= mapping[i];
    mapping[0] ^= 0xff;
    char first;
    if (pread(fd, &first, 1, 0) != 1 || first != content[0]) mismatch = 1;
    if (munmap(mapping, page) < 0) mismatch = 1;
    close(fd);
    if (mismatch) {
        errno = 0;
        return fail(T("private file mapping contents"));
    }
    return 0;
}

int main(void)
{
    setlocale(LC_ALL, "");
    bindtextdomain("memtest", "/usr/share/locale");
    bind_textdomain_codeset("memtest", "UTF-8");
    textdomain("memtest");
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0 || (size_t)page > SIZE_MAX / 3) return fail(T("page size"));
    puts(T("memtest: user memory test starting"));
    if (run_heap_stress()) return fail(T("heap stress"));
    if (run_realloc()) return fail(T("calloc and realloc"));
    if (run_anonymous_mapping((size_t)page)) return 1;
    if (run_file_mapping((size_t)page)) return 1;
    puts(T("memtest: all checks passed"));
    return 0;
}
