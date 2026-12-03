#include "process.h"
#include "process.cpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

namespace {

const char *self_path = nullptr;
int checks = 0;
int failures = 0;
volatile sig_atomic_t cooperative_stop = 0;
constexpr size_t DualStreamPrebuffer = 4096;

void cooperative_sigterm(int) { cooperative_stop = 1; }

void check(bool condition, const char *message)
{
    ++checks;
    if (!condition) {
        ++failures;
        fprintf(stderr, "FAIL: %s\n", message);
    }
}

void sleep_ms(long milliseconds)
{
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000;
    delay.tv_nsec = (milliseconds % 1000) * 1000000L;
    while (nanosleep(&delay, &delay) < 0 && errno == EINTR) {}
}

double now_seconds()
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) / 1e9;
}

bool write_all(int fd, const char *bytes, size_t length)
{
    size_t written = 0;
    while (written < length) {
        ssize_t result = write(fd, bytes + written, length - written);
        if (result > 0) written += static_cast<size_t>(result);
        else if (result < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

bool append_marker(const char *path, char marker)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return false;
    bool written = write_all(fd, &marker, 1);
    close(fd);
    return written;
}

void wait_for_release_file(const char *path)
{
    while (access(path, F_OK) < 0) sleep_ms(1);
}

int child_main(int argc, char **argv)
{
    if (argc < 2) return 90;
    if (strcmp(argv[1], "--child-locale") == 0) {
        const char *lc_all = getenv("LC_ALL");
        const char *lang = getenv("LANG");
        char values[256];
        int length = snprintf(values, sizeof(values), "%s|%s\n",
            lc_all ? lc_all : "<unset>", lang ? lang : "<unset>");
        if (length < 0 || static_cast<size_t>(length) >= sizeof(values)) return 101;
        return write_all(STDOUT_FILENO, values, static_cast<size_t>(length)) ? 0 : 102;
    }
    if (strcmp(argv[1], "--child-streams") == 0) {
        if (!write_all(STDOUT_FILENO, "alpha\n", 6) ||
            !write_all(STDERR_FILENO, "beta\n", 5)) return 91;
        return 7;
    }
    if (strcmp(argv[1], "--child-slow") == 0) {
        for (int i = 0; i < 5; ++i) {
            sleep_ms(35);
            if (!write_all(STDOUT_FILENO, "x", 1)) return 92;
        }
        return 0;
    }
    if (strcmp(argv[1], "--child-wait") == 0) {
        for (;;) pause();
    }
    if (strcmp(argv[1], "--child-cooperative-stop") == 0) {
        struct sigaction action = {};
        action.sa_handler = cooperative_sigterm;
        sigemptyset(&action.sa_mask);
        if (sigaction(SIGTERM, &action, nullptr) < 0) return 110;
        if (!write_all(STDOUT_FILENO, "ready\n", 6)) return 111;
        while (!cooperative_stop) sleep_ms(1);
        sleep_ms(350);
        return write_all(STDOUT_FILENO, "cleanup complete\n", 17) ? 0 : 112;
    }
    if (strcmp(argv[1], "--child-window-streams") == 0) {
        char bytes[4096];
        memset(bytes, 'w', sizeof(bytes));
        for (unsigned i = 0; i < 512; ++i)
            if (!write_all(STDOUT_FILENO, bytes, sizeof(bytes)) ||
                !write_all(STDERR_FILENO, bytes, sizeof(bytes))) return 113;
        return 0;
    }
    if (strcmp(argv[1], "--child-flood") == 0) {
        static char bytes[65536];
        memset(bytes, 'f', sizeof(bytes));
        const size_t out_length = 64u * 1024u * 1024u + 4097u;
        const size_t err_length = 1024u * 1024u + 4097u;
        size_t done = 0;
        while (done < out_length) {
            size_t count = out_length - done;
            if (count > sizeof(bytes)) count = sizeof(bytes);
            if (!write_all(STDOUT_FILENO, bytes, count)) return 93;
            done += count;
        }
        done = 0;
        while (done < err_length) {
            size_t count = err_length - done;
            if (count > sizeof(bytes)) count = sizeof(bytes);
            if (!write_all(STDERR_FILENO, bytes, count)) return 94;
            done += count;
        }
        return 0;
    }
    if (strcmp(argv[1], "--child-dual-flood") == 0 && argc > 3) {
        static char bytes[65536];
        memset(bytes, 'd', sizeof(bytes));
        pid_t writer = fork();
        if (writer < 0) return 97;
        if (writer == 0) {
            if (!write_all(STDOUT_FILENO, bytes, DualStreamPrebuffer) ||
                !append_marker(argv[2], 'O')) _exit(98);
            wait_for_release_file(argv[3]);
            size_t done = DualStreamPrebuffer;
            while (done < 256u * 1024u) {
                size_t count = 256u * 1024u - done;
                if (count > sizeof(bytes)) count = sizeof(bytes);
                if (!write_all(STDOUT_FILENO, bytes, count)) _exit(98);
                done += count;
            }
            _exit(0);
        }
        if (!write_all(STDERR_FILENO, bytes, DualStreamPrebuffer) ||
            !append_marker(argv[2], 'E')) return 99;
        wait_for_release_file(argv[3]);
        size_t done = DualStreamPrebuffer;
        while (done < 256u * 1024u) {
            size_t count = 256u * 1024u - done;
            if (count > sizeof(bytes)) count = sizeof(bytes);
            if (!write_all(STDERR_FILENO, bytes, count)) return 99;
            done += count;
        }
        int status = 0;
        pid_t waited;
        do { waited = waitpid(writer, &status, 0); } while (waited < 0 && errno == EINTR);
        if (waited != writer) return 100;
        return WIFEXITED(status) ? WEXITSTATUS(status) : 100;
    }
    if ((strcmp(argv[1], "--child-orphan") == 0 ||
         strcmp(argv[1], "--child-orphan-closed") == 0) && argc > 2) {
        int closed_streams = strcmp(argv[1], "--child-orphan-closed") == 0;
        pid_t descendant = fork();
        if (descendant < 0) return 95;
        if (descendant == 0) {
            if (closed_streams) {
                close(STDOUT_FILENO);
                close(STDERR_FILENO);
            }
            signal(SIGTERM, SIG_IGN);
            for (;;) {
                int fd = open(argv[2], O_WRONLY | O_CREAT | O_APPEND, 0600);
                if (fd >= 0) {
                    (void)write(fd, ".", 1);
                    close(fd);
                }
                sleep_ms(15);
            }
        }
        return 0;
    }
    return 96;
}

bool finish(relief::Process &process, unsigned budget = 65536, int max_steps = 12000)
{
    for (int i = 0; i < max_steps && process.running(); ++i) {
        process.step(budget);
        sleep_ms(1);
    }
    return !process.running();
}

void test_streams_exit_and_budget()
{
    relief::Process process;
    const char *argv[] = {self_path, "--child-streams", nullptr};
    const double before_start = now_seconds();
    check(process.start(argv), "start a real helper process");
    check(now_seconds() - before_start < 0.5, "start returns without waiting for the child");
    check(process.running() && process.exit_code() == -1, "running process has no exit code yet");
    sleep_ms(25);
    const size_t before_bytes = process.output_size() + process.errors_size();
    process.step(3);
    const size_t after_bytes = process.output_size() + process.errors_size();
    check(after_bytes - before_bytes <= 3, "step respects one shared stdout/stderr read budget");
    check(finish(process), "streams helper completes");
    check(process.exit_code() == 7, "normal exit status is preserved");
    check(process.exec_error() == 0, "successful exec has no exec error");
    check(process.output_size() == 6 && memcmp(process.output(), "alpha\n", 6) == 0,
        "stdout is captured separately");
    check(process.errors_size() == 5 && memcmp(process.errors(), "beta\n", 5) == 0,
        "stderr is captured separately");
}

void test_slow_process_is_pollable()
{
    relief::Process process;
    const char *argv[] = {self_path, "--child-slow", nullptr};
    const double before = now_seconds();
    check(process.start(argv), "start slow helper");
    process.step(64);
    check(now_seconds() - before < 0.25, "step stays responsive while child is sleeping");
    check(finish(process), "slow helper eventually completes");
    check(process.output_size() == 5, "slow output is drained while polling");
}

void test_child_locale_is_normalized_without_changing_parent()
{
    const char *current_lc_all = getenv("LC_ALL");
    const char *current_lang = getenv("LANG");
    char *saved_lc_all = current_lc_all ? strdup(current_lc_all) : nullptr;
    char *saved_lang = current_lang ? strdup(current_lang) : nullptr;
    bool snapshot_ok = (!current_lc_all || saved_lc_all) && (!current_lang || saved_lang);
    check(snapshot_ok, "save parent locale environment");
    if (!snapshot_ok) {
        free(saved_lc_all);
        free(saved_lang);
        return;
    }

    bool forced = setenv("LC_ALL", "zh_CN.UTF-8", 1) == 0 &&
        setenv("LANG", "zh_CN.UTF-8", 1) == 0;
    check(forced, "set a non-C parent locale for the subprocess test");
    if (forced) {
        relief::Process process;
        const char *argv[] = {self_path, "--child-locale", nullptr};
        check(process.start(argv), "start a real child under the parent GUI locale");
        check(finish(process), "locale helper child completes");
        check(process.output_size() == 4 && memcmp(process.output(), "C|C\n", 4) == 0,
            "child receives LC_ALL=C and LANG=C");
        check(getenv("LC_ALL") && strcmp(getenv("LC_ALL"), "zh_CN.UTF-8") == 0 &&
            getenv("LANG") && strcmp(getenv("LANG"), "zh_CN.UTF-8") == 0,
            "launching a child leaves the parent GUI locale unchanged");
    }

    bool restored_lc_all = saved_lc_all ? setenv("LC_ALL", saved_lc_all, 1) == 0 :
        unsetenv("LC_ALL") == 0;
    bool restored_lang = saved_lang ? setenv("LANG", saved_lang, 1) == 0 :
        unsetenv("LANG") == 0;
    check(restored_lc_all && restored_lang, "restore parent locale environment");
    free(saved_lc_all);
    free(saved_lang);
}

void test_exec_failure()
{
    relief::Process process;
    const char *argv[] = {"/definitely/not/a/app-process-command", nullptr};
    check(process.start(argv), "exec failure is reported asynchronously");
    check(finish(process), "failed exec is reaped");
    check(process.exec_error() == ENOENT, "exec errno survives the close-on-exec pipe");
    check(process.exit_code() == 127, "failed exec receives conventional status 127");
}

void test_output_caps_and_drain()
{
    relief::Process process;
    const char *argv[] = {self_path, "--child-flood", nullptr};
    check(process.start(argv), "start output flood");
    check(finish(process, 65536, 30000), "flood is drained after capture reaches its caps");
    check(process.output_size() == 64u * 1024u * 1024u, "stdout capture is capped at 64 MiB");
    check(process.errors_size() == 1024u * 1024u, "stderr capture is capped at 1 MiB");
    check(process.truncated(), "discarded output is reported as truncated");
    check(process.exit_code() == 0, "flood child can exit after excess output is discarded");
}

void test_dual_stream_fairness()
{
    const char *tmp = getenv("TMPDIR");
    if (!tmp) tmp = "/tmp";
    char ready_path[4096];
    char release_path[4096];
    snprintf(ready_path, sizeof(ready_path), "%s/app-process-dual-ready-%ld", tmp,
        static_cast<long>(getpid()));
    snprintf(release_path, sizeof(release_path), "%s/app-process-dual-release-%ld", tmp,
        static_cast<long>(getpid()));
    unlink(ready_path);
    unlink(release_path);

    relief::Process process;
    const char *argv[] = {self_path, "--child-dual-flood", ready_path, release_path, nullptr};
    bool started = process.start(argv);
    check(started, "start simultaneous stdout and stderr writers");
    bool both_ready = false;
    double ready_deadline = now_seconds() + 3.0;
    while (started && !both_ready && now_seconds() < ready_deadline) {
        struct stat ready = {};
        both_ready = stat(ready_path, &ready) == 0 && ready.st_size >= 2;
        if (!both_ready) sleep_ms(1);
    }
    check(both_ready, "both writers buffer a 4 KiB chunk before fairness polling");
    if (both_ready) {
        process.step(2 * DualStreamPrebuffer);
        check(process.output_size() + process.errors_size() <= 2 * DualStreamPrebuffer,
            "one step shares its byte budget across both ready output streams");
        check(process.output_size() == DualStreamPrebuffer &&
            process.errors_size() == DualStreamPrebuffer,
            "a busy stdout stream does not starve ready stderr");
    }

    int release_fd = open(release_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    check(release_fd >= 0, "release both producers after the deterministic fairness poll");
    if (release_fd >= 0) close(release_fd);
    else if (started) process.cancel();
    check(finish(process), "both blocked writers complete when both pipes are drained");
    check(process.output_size() == 256u * 1024u && process.errors_size() == 256u * 1024u,
        "simultaneous stream output is fully retained");
    unlink(ready_path);
    unlink(release_path);
}

void test_cancel_and_start_guards()
{
    relief::Process process;
    const char *argv[] = {self_path, "--child-wait", nullptr};
    check(process.start(argv), "start cancelable process");
    check(!process.start(argv), "second start does not replace a live child");
    sleep_ms(20);
    check(process.cancel(), "cancel sends a signal to the operation process group");
    check(finish(process), "canceled process is reaped");
    check(process.exit_code() == 128 + SIGTERM, "TERM cancellation reports signal status");

    relief::Process protected_process;
    check(protected_process.start(argv, false),
        "start a noncancelable process");
    check(!protected_process.cancel(), "noncancelable operation rejects cancel");
}

void test_orphan_pipe_holder_is_cleaned(const char *mode, const char *suffix)
{
    char path[4096];
    const char *tmp = getenv("TMPDIR");
    if (!tmp) tmp = "/tmp";
    snprintf(path, sizeof(path), "%s/app-process-orphan-%s-%ld", tmp, suffix,
        static_cast<long>(getpid()));
    unlink(path);
    relief::Process process;
    const char *argv[] = {self_path, mode, path, nullptr};
    const double before = now_seconds();
    check(process.start(argv), "start helper which leaves a pipe-holding descendant");
    check(finish(process), "leader exit does not leave polling hung on descendant pipes");
    check(now_seconds() - before < 2.0, "descendant cleanup is bounded");
    sleep_ms(60);
    struct stat first = {};
    bool has_marker = stat(path, &first) == 0;
    check(has_marker, "descendant wrote a runtime marker before cleanup");
    sleep_ms(120);
    struct stat later = {};
    bool still_stable = stat(path, &later) == 0 && has_marker && later.st_size == first.st_size;
    check(still_stable,
        strcmp(suffix, "open") == 0 ? "pipe-holding descendant is terminated after leader exit" :
            "closed-stream descendant is terminated after leader exit");
    unlink(path);
}

void test_repeated_start()
{
    relief::Process process;
    const char *argv[] = {self_path, "--child-streams", nullptr};
    check(process.start(argv), "first run starts");
    check(finish(process), "first run completes");
    check(process.start(argv), "completed process can be safely replaced");
    check(finish(process), "replacement run completes");
    check(process.exit_code() == 7 && process.output_size() == 6,
        "replacement run resets completed output and status");


}

void test_cooperative_stop_and_consumed_streams()
{
    relief::Process process;
    const char *stop[] = {self_path, "--child-cooperative-stop", nullptr};
    check(process.start(stop), "start a worker with cooperative cleanup");
    double started = now_seconds();
    while (!process.output_size() && process.running() && now_seconds() - started < 2.0) {
        process.step(8192);
        sleep_ms(1);
    }
    check(process.output_size() == 6, "worker publishes readiness after installing its signal handler");
    check(process.request_stop(), "request_stop signals the worker leader");
    check(finish(process), "cooperative worker completes cleanup without forced escalation");
    check(process.exit_code() == 0 && strstr(process.output(), "cleanup complete"),
        "worker survives cleanup longer than the generic cancellation kill grace");
    process.consume_output(6);
    check(!strcmp(process.output(), "cleanup complete\n"), "consuming a prefix retains the following record");
    process.consume_output(static_cast<size_t>(-1));
    check(!process.output_size() && !*process.output(), "oversized consume empties the captured output safely");

    const char *streams[] = {self_path, "--child-window-streams", nullptr};
    check(process.start(streams), "start streaming worker for bounded capture windows");
    size_t output = 0, errors = 0;
    started = now_seconds();
    while (process.running() && now_seconds() - started < 5.0) {
        process.step(16384);
        output += process.output_size(); errors += process.errors_size();
        process.consume_output(process.output_size()); process.consume_errors(process.errors_size());
        sleep_ms(1);
    }
    check(!process.running() && process.exit_code() == 0, "streaming worker exits while the consumer drains windows");
    check(output == 2u * 1024u * 1024u && errors == 2u * 1024u * 1024u && !process.truncated(),
        "consumed stderr beyond the capture limit preserves every newer byte");
}

} // namespace

int main(int argc, char **argv)
{
    if (argc > 1 && strncmp(argv[1], "--child-", 8) == 0) return child_main(argc, argv);
    char resolved[4096];
    if (!realpath(argv[0], resolved)) {
        perror("realpath");
        return 2;
    }
    self_path = strdup(resolved);
    if (!self_path) return 2;

    test_streams_exit_and_budget();
    test_slow_process_is_pollable();
    test_child_locale_is_normalized_without_changing_parent();
    test_exec_failure();
    test_output_caps_and_drain();
    test_dual_stream_fairness();
    test_cancel_and_start_guards();
    test_orphan_pipe_holder_is_cleaned("--child-orphan", "open");
    test_orphan_pipe_holder_is_cleaned("--child-orphan-closed", "closed");
    test_repeated_start();
    test_cooperative_stop_and_consumed_streams();

    free(const_cast<char *>(self_path));
    if (failures) {
        fprintf(stderr, "Application process tests: %d/%d checks failed\n", failures, checks);
        return 1;
    }
    printf("Application process tests: %d checks passed\n", checks);
    return 0;
}
