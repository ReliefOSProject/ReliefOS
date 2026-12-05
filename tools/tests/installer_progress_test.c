#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <spawn.h>
#include <sys/mount.h>

/** @brief Count progress output without writing a real terminal or serial port. */
static int progress_printf(const char *format, ...);
static int progress_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                          const posix_spawnattr_t *attributes, char *const argv[], char *const envp[]);
#define posix_spawn progress_spawn
#define printf progress_printf
#include "../../userland/apps/installer/install_ops.c"
#undef printf
#undef posix_spawn

static unsigned output_calls, refresh_calls, last_package_progress;
static unsigned long test_time;

/** @brief Count status output emitted by production progress presentation. */
static int progress_printf(const char *format, ...)
{
    (void)format;
    ++output_calls;
    return 1;
}

/** @brief Supply a controlled monotonic clock to the presentation throttle. */
unsigned long reliefos_uptime_ms(void) { return test_time; }
/** @brief Count GUI refreshes; the host test owns no application window. */
void refresh_ui(void)
{
    ++refresh_calls;
    if (strcmp(status_text, "Installing packages") == 0 || strcmp(status_text, "Running package hooks") == 0)
        last_package_progress = progress_value;
}

/** @brief Use a short-lived child and publish the download milestone before it exits. */
static int progress_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                          const posix_spawnattr_t *attributes, char *const argv[], char *const envp[])
{
    assert(strcmp(path, "/usr/libexec/reliefos/arch-online-install") == 0);
    assert(strcmp(argv[1], "install") == 0);
    char marker[512];
    assert(snprintf(marker, sizeof(marker), "%s/packages-downloaded", argv[2]) < (int)sizeof(marker));
    FILE *file = fopen(marker, "w");
    assert(file && fclose(file) == 0);
    /* Split a record across writes and leave the final snapshot immediately
     * before exit. The production reader must retain both without waiting for
     * a full line in its UI loop or losing the tail when waitpid succeeds. */
    char *const child[] = {(char *)"sh", (char *)"-c", (char *)
        "printf '@reliefos-package 3 3 1 2 2 50 100'; sleep 0.1; "
        "printf '\talpha\t-\t-\n'; sleep 0.1; "
        "printf '@reliefos-package 4 3 3 2 2 100 100\t-\t-\t-\n'", NULL};
    return posix_spawn(pid, "/bin/sh", actions, attributes, child, envp);
}

/** @brief Short I/O slices must not turn either frontend into a per-slice logger. */
int main(int argc, char **argv)
{
    assert(argc == 2);
    installer_tty_mode = 1;
    test_time = 1000;
    assert(installer_online_run("install", argv[1], 32, "Downloading packages") == 0);
    assert(last_package_progress > 32 && last_package_progress < 83);
    assert(last_package_progress == 82);
    assert(package_progress.phase == INSTALLER_PACKAGES_HOOKS);
    assert(package_progress.completed == 3 && package_progress.total == 3);
    puts("PASS installer progress: separate download/install stages");
    return 0;
}
