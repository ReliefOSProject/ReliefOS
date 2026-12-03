/* Check device access in a disposable booted guest without writing sectors. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/** @brief Verify read access and metadata for the mounted ESP and root device.
 * @param argc Argument count.
 * @param argv Program, ESP device path and root device path.
 * @return Zero on success or one on validation failure.
 */
int main(int argc, char **argv)
{
    if (argc != 3 || getuid()) return 1;
    struct stat boot, root, esp, data;
    unsigned char magic[2];
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0 || stat("/boot", &boot) || stat("/", &root) ||
        fstat(fd, &esp) || stat(argv[2], &data) ||
        !S_ISBLK(esp.st_mode) || !S_ISBLK(data.st_mode) ||
        boot.st_dev != esp.st_rdev || root.st_dev != data.st_rdev ||
        pread(fd, magic, 2, 510) != 2 || magic[0] != 0x55 || magic[1] != 0xaa) {
        perror("block metadata identity/read");
        return 1;
    }
    char ordinary_path[] = "/tmp/lsblk-metadata.XXXXXX";
    unsigned char ordinary[512];
    memset(ordinary, 'Q', sizeof(ordinary));
    ordinary[510] = 'X';
    ordinary[511] = 'Y';
    int fixture = mkstemp(ordinary_path);
    if (fixture < 0 || write(fixture, ordinary, sizeof(ordinary)) != sizeof(ordinary) ||
        fchmod(fixture, 0644) || close(fixture)) return 1;
    pid_t child = fork();
    if (child < 0) return 1;
    if (!child) {
        if (setgroups(0, NULL) || setresgid(1000, 1000, 1000) ||
            setresuid(1000, 1000, 1000) || pread(fd, magic, 2, 510) != 2 ||
            magic[0] != 0x55 || magic[1] != 0xaa) _exit(2);
        /* An inherited readable fd works; opening a new root-only device
         * must still honor the device's Linux DAC permissions. */
        int denied = open(argv[1], O_RDONLY);
        if (denied >= 0 || errno != EACCES) _exit(3);
        /* Unknown Linux open bits must not become kernel descriptor-kind
         * flags and redirect an ordinary readable file into raw disk I/O. */
        const unsigned int injected[] = {0, 0x02000000u, 0x12000000u};
        for (unsigned i = 0; i < sizeof(injected) / sizeof(injected[0]); ++i) {
            int plain = syscall(SYS_openat, AT_FDCWD, ordinary_path,
                                O_RDONLY | injected[i], 0);
            if (plain < 0 || pread(plain, magic, 2, 510) != 2 ||
                magic[0] != 'X' || magic[1] != 'Y' || lseek(plain, 510, SEEK_SET) != 510 ||
                read(plain, magic, 2) != 2 || magic[0] != 'X' || magic[1] != 'Y') _exit(4 + i);
            close(plain);
        }
        _exit(0);
    }
    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status)) return 1;
    if (WEXITSTATUS(status)) {
        printf("FAIL block metadata: child check %d\n", WEXITSTATUS(status));
        return 1;
    }
    close(fd);
    unlink(ordinary_path);
    puts("PASS block metadata: root read, inherited read after UID drop, open DAC, filtered open flags, stat/mount identity");
    return 0;
}
