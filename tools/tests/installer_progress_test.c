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
    copy_total_bytes = 1024 * 1024;
    for (unsigned tty = 0; tty < 2; ++tty) {
        installer_tty_mode = tty;
        output_calls = refresh_calls = 0;
        test_time = 1000 * (tty + 1);
        for (unsigned i = 0; i < 100; ++i) {
            copy_done_bytes = i * 4096;
            show_copy_progress("/target/file");
        }
        assert(output_calls <= 2);
        assert(refresh_calls == 1u);
        unsigned before = output_calls;
        test_time += COPY_PRESENT_INTERVAL_MS;
        show_copy_progress("/target/next-file");
        assert(output_calls > before);
    }
    /* Advancing the clock between many tiny files must not defeat TTY
     * deduplication merely because the pathname changes at the same percent. */
    installer_tty_mode = 1;
    copy_done_bytes = 0;
    output_calls = 0;
    for (unsigned i = 0; i < 100; ++i) {
        char name[64];
        snprintf(name, sizeof(name), "/target/terminfo/file-%u", i);
        test_time += COPY_PRESENT_INTERVAL_MS;
        show_copy_progress(name);
    }
    assert(output_calls <= 2);
    assert(strstr(detail_text, "/target/terminfo/file-99"));
    unsigned before = output_calls;
    copy_done_bytes = copy_total_bytes / 2;
    test_time += COPY_PRESENT_INTERVAL_MS;
    show_copy_progress("/target/big-file");
    assert(output_calls > before);
    /* Links and empty files take work even with zero newly copied bytes. */
    copy_total = 100;
    copy_done = 50;
    copy_done_bytes = 0;
    test_time += COPY_PRESENT_INTERVAL_MS;
    show_copy_progress("/target/lib/link.so");
    assert(progress_value > 35 && progress_value < 90);
    assert(strstr(detail_text, "50/100"));
    assert(strstr(detail_text, "/target/lib/link.so"));
    copy_done_bytes = copy_total_bytes;
    copy_done = copy_total;
    test_time += COPY_PRESENT_INTERVAL_MS;
    show_copy_progress("/target");
    assert(progress_value == 90);
    assert(installer_online_run("install", argv[1], 32, "Downloading packages") == 0);
    assert(package_progress > 32 && package_progress < 83);
    puts("PASS installer progress: bounded copy output and separate download/install stages");
    return 0;
}
