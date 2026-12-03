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

static unsigned output_calls, refresh_calls, package_progress;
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
    if (strcmp(status_text, "Installing packages") == 0) package_progress = progress_value;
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
    char *const child[] = {(char *)"sleep", (char *)"0.3", NULL};
    return posix_spawn(pid, "/bin/sleep", actions, attributes, child, envp);
}

/** @brief Short I/O slices must not turn either frontend into a per-slice logger. */
int main(int argc, char **argv)
{
    assert(argc == 2);
    installer_tty_mode = 1;
    test_time = 1000;
    assert(installer_online_run("install", argv[1], 32, "Downloading packages") == 0);
    assert(package_progress > 32 && package_progress < 83);
    puts("PASS installer progress: separate download/install stages");
    return 0;
}
