#define _GNU_SOURCE
#include "../../userland/apps/installer/installer_job.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int busy_worker(void *context, struct installer_job_packet *final)
{
    int ready = *(int *)context;
    struct installer_job_packet packet = {0};
    for (unsigned i = 0; i < 10000; ++i) {
        packet.progress = i % 100;
        snprintf(packet.message, sizeof(packet.message), "copy %u", i);
        installer_job_publish(&packet);
    }
    assert(write(ready, "x", 1) == 1);
    close(ready);
    strcpy(final->message, "complete");
    strcpy(final->boot_file, "/EFI/ReliefOS/test/grubx64.efi");
    final->progress = 100;
    return -ENOSPC;
}

static int failed_worker(void *context, struct installer_job_packet *final)
{
    (void)context; (void)final;
    _exit(7);
}

static volatile sig_atomic_t stop_requested;
static void request_stop(int signal_number) { (void)signal_number; stop_requested = 1; }

static int cancelable_worker(void *context, struct installer_job_packet *final)
{
    int ready = *(int *)context;
    struct sigaction action = {.sa_handler = request_stop};
    sigemptyset(&action.sa_mask);
    assert(!sigaction(SIGTERM, &action, NULL));
    assert(write(ready, "x", 1) == 1);
    close(ready);
    while (!stop_requested) usleep(1000);
    strcpy(final->message, "cleanup complete");
    return -ECANCELED;
}

static uint64_t now_ms(void)
{
    struct timespec now;
    assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

static int finish(struct installer_job *job)
{
    int result;
    uint64_t started = now_ms();
    do {
        result = installer_job_step(job);
        if (result > 0) usleep(1000);
        assert(now_ms() - started < 3000);
    } while (result > 0);
    return result;
}

static void test_completion_with_open_writer(int status)
{
    int progress[2], release[2];
    assert(!pipe2(progress, O_NONBLOCK));
    assert(!pipe(release));
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(release[1]);
        struct installer_job_packet packet = {.complete = 1, .progress = 100};
        assert(write(progress[1], &packet, sizeof(packet)) == sizeof(packet));
        char command;
        assert(read(release[0], &command, 1) == 1);
        _exit(status);
    }
    close(release[0]);
    struct installer_job state = {.pid = child, .fd = progress[0]};
    struct pollfd ready = {.fd = progress[0], .events = POLLIN};
    assert(poll(&ready, 1, 2000) == 1);
    assert(installer_job_step(&state) == 1 && state.complete);
    unsigned pending_progress = state.latest.progress;
    assert(write(release[1], "q", 1) == 1);
    close(release[1]);
    /* An inherited writer keeps the pipe open after the direct child exits. */
    assert(finish(&state) == (status ? -EIO : 0));
    assert(pending_progress == 0);
    assert(state.final.progress == 100);
    close(progress[1]);
}

int main(void)
{
    int notify[2];
    assert(!pipe(notify));
    struct installer_job state;
    assert(!installer_job_start(&state, busy_worker, &notify[1], NULL));
    close(notify[1]);
    /* A stalled UI must not stop the worker's file-copy progress. */
    struct pollfd ready = {.fd = notify[0], .events = POLLIN};
    assert(poll(&ready, 1, 2000) == 1);
    close(notify[0]);
    int result;
    do {
        result = installer_job_step(&state);
        if (result > 0) usleep(1000);
    } while (result > 0);
    assert(!result && state.complete);
    assert(state.final.result == -ENOSPC);
    assert(state.final.progress == 100 && !strcmp(state.final.message, "complete"));
    assert(!strcmp(state.final.boot_file, "/EFI/ReliefOS/test/grubx64.efi"));
    assert(!installer_job_start(&state, failed_worker, NULL, NULL));
    do {
        result = installer_job_step(&state);
        if (result > 0) usleep(1000);
    } while (result > 0);
    assert(result < 0 && !state.complete);

    assert(!pipe(notify));
    assert(!installer_job_start(&state, cancelable_worker, &notify[1], NULL));
    close(notify[1]);
    ready = (struct pollfd){.fd = notify[0], .events = POLLIN};
    assert(poll(&ready, 1, 2000) == 1);
    close(notify[0]);
    assert(!installer_job_request_stop(&state));
    assert(!finish(&state));
    assert(state.final.result == -ECANCELED && !strcmp(state.final.message, "cleanup complete"));

    /* Final result delivery must terminate if a live UI stops consuming. */
    assert(!pipe(notify));
    assert(!installer_job_start(&state, busy_worker, &notify[1], NULL));
    close(notify[1]);
    ready = (struct pollfd){.fd = notify[0], .events = POLLIN};
    assert(poll(&ready, 1, 2000) == 1);
    close(notify[0]);
    uint64_t started = now_ms();
    siginfo_t observed;
    do {
        memset(&observed, 0, sizeof(observed));
        assert(!waitid(P_PID, (id_t)state.pid, &observed, WEXITED | WNOHANG | WNOWAIT));
        if (!observed.si_pid) usleep(1000);
        assert(now_ms() - started < 3000);
    } while (!observed.si_pid);
    assert(finish(&state) < 0);
    test_completion_with_open_writer(0);
    test_completion_with_open_writer(7);
    puts("PASS nonblocking progress, bounded final delivery, cancellation cleanup and abnormal worker exit");
}
