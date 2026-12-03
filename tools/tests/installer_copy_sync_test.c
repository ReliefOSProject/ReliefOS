#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/mount.h>

static int fixture_syncfs(int fd);
#define syncfs fixture_syncfs
#include "../../userland/apps/installer/install_ops.c"
#undef syncfs

static unsigned filesystem_sync_calls, publish_calls;
static int fail_filesystem_sync;

static int fixture_syncfs(int fd)
{
    struct stat st;
    assert(!strcmp(status_text, "Synchronizing target filesystem"));
    assert(fstat(fd, &st) == 0 && S_ISDIR(st.st_mode));
    ++filesystem_sync_calls;
    if (fail_filesystem_sync) { errno = EIO; return -1; }
    return 0;
}

int reliefos_boot_install_instance_release(const struct reliefos_boot_install_options *options,
    const char *bundle, const char *esp, const char *release)
{
    (void)options;
    assert(!strcmp(status_text, "Installing bootloaders"));
    assert(!strcmp(bundle, "/verified/bundle"));
    assert(!strcmp(esp, INSTALL_ESP_VOLUME));
    assert(!strcmp(release, "test-release"));
    assert(filesystem_sync_calls && !fail_filesystem_sync);
    ++publish_calls;
    return 0;
}

void refresh_ui(void) {}
unsigned long reliefos_uptime_ms(void) { return 0; }

int main(int argc, char **argv)
{
    assert(argc == 2);
    struct reliefos_boot_install_options options = {0};
    const char *failure = NULL;
    installer_tty_mode = 1;
    fail_filesystem_sync = 1;
    assert(install_boot_after_root_sync(argv[1], &options, "/verified/bundle",
                                        "test-release", &failure) == -EIO);
    assert(!strcmp(failure, "Could not synchronize target filesystem"));
    assert(publish_calls == 0 && filesystem_sync_calls == 1);
    fail_filesystem_sync = 0;
    assert(install_boot_after_root_sync(argv[1], &options, "/verified/bundle",
                                        "test-release", &failure) == 0);
    assert(publish_calls == 1 && filesystem_sync_calls == 2);
    puts("PASS online installation sync failure blocks boot publication");
    return 0;
}
