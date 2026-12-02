#define _GNU_SOURCE
#include <errno.h>
#include <libintl.h>
#include <locale.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define DEFAULT_ROUNDS 8000000ULL
#define MAX_ROUNDS 200000000ULL
#define SAMPLE_INTERVAL 262144ULL
#define T(text) gettext(text)

static int parse_positive(const char *text, unsigned long long maximum,
                          unsigned long long *value)
{
    char *end;
    errno = 0;
    unsigned long long parsed = strtoull(text, &end, 10);
    if (errno || end == text || *end || text[0] == '-' || !parsed || parsed > maximum)
        return -1;
    *value = parsed;
    return 0;
}

static int run_worker(unsigned int worker, int cpu, unsigned long long rounds)
{
    cpu_set_t wanted, actual;
    uint64_t checksum = 0x9e3779b97f4a7c15ULL ^ ((uint64_t)worker << 32);
    CPU_ZERO(&wanted);
    CPU_SET(cpu, &wanted);
    if (sched_setaffinity(0, sizeof(wanted), &wanted) < 0 ||
        sched_getaffinity(0, sizeof(actual), &actual) < 0) {
        perror(T("smptest: affinity"));
        return 1;
    }
    if (CPU_COUNT(&actual) != 1 || !CPU_ISSET(cpu, &actual)) {
        fprintf(stderr, T("smptest: worker %u affinity mismatch\n"), worker);
        return 1;
    }
    for (uint64_t i = 0; i < rounds; ++i) {
        checksum ^= i + ((uint64_t)worker << 17);
        checksum = checksum * 6364136223846793005ULL + 1442695040888963407ULL;
        checksum ^= checksum >> 29;
        if ((i & (SAMPLE_INTERVAL - 1)) == 0) {
            int observed = sched_getcpu();
            if (observed != cpu) {
                fprintf(stderr, T("smptest: worker %u expected CPU %d, observed %d\n"),
                        worker, cpu, observed);
                return 1;
            }
            sched_yield();
        }
    }
    printf(T("smptest: worker=%u pid=%ld cpu=%d checksum=%016llx\n"),
           worker, (long)getpid(), cpu, (unsigned long long)checksum);
    return 0;
}

int main(int argc, char **argv)
{
    cpu_set_t available;
    int cpus[CPU_SETSIZE];
    pid_t workers[CPU_SETSIZE];
    unsigned int count = 0, created = 0, failures = 0;
    unsigned long long worker_count, rounds = DEFAULT_ROUNDS;

    setlocale(LC_ALL, "");
    bindtextdomain("smptest", "/usr/share/locale");
    bind_textdomain_codeset("smptest", "UTF-8");
    textdomain("smptest");
    if (argc > 3 || sched_getaffinity(0, sizeof(available), &available) < 0) {
        if (argc <= 3) perror(T("smptest: get affinity"));
        else fputs(T("Usage: smptest [workers [rounds]]\n"), stderr);
        return 1;
    }
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu)
        if (CPU_ISSET(cpu, &available)) cpus[count++] = cpu;
    if (!count) {
        fputs(T("smptest: no available CPUs\n"), stderr);
        return 1;
    }
    worker_count = count;
    if ((argc > 1 && parse_positive(argv[1], count, &worker_count) < 0) ||
        (argc > 2 && parse_positive(argv[2], MAX_ROUNDS, &rounds) < 0)) {
        fprintf(stderr, T("Usage: smptest [workers [rounds]] (workers <= %u, rounds <= %llu)\n"),
                count, MAX_ROUNDS);
        return 2;
    }
    printf(T("smptest: starting %llu workers on %u available CPUs, rounds=%llu\n"),
           worker_count, count, rounds);
    fflush(stdout);
    for (unsigned int worker = 0; worker < worker_count; ++worker) {
        pid_t pid = fork();
        if (pid < 0) {
            perror(T("smptest: fork"));
            ++failures;
            break;
        }
        if (!pid) {
            int result = run_worker(worker, cpus[worker], rounds);
            fflush(stdout);
            fflush(stderr);
            _exit(result);
        }
        workers[created++] = pid;
    }
    for (unsigned int i = 0; i < created; ++i) {
        int status;
        pid_t result;
        do result = waitpid(workers[i], &status, 0); while (result < 0 && errno == EINTR);
        if (result < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) ++failures;
    }
    if (failures) {
        fprintf(stderr, T("smptest: FAIL (%u workers, %u failures)\n"), created, failures);
        return 1;
    }
    printf(T("smptest: PASS (%u workers, %u available CPUs)\n"), created, count);
    return 0;
}
