/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/** @brief Require a production-launcher property and report its native error.
 * @param condition Expected condition. @param expression Diagnostic text. */
static void require(bool condition, const char *expression)
{
    if (condition) return;
    fprintf(stderr, "[sandbox-probe] FAIL %s errno=%d\n", expression, errno);
    exit(1);
}
#define CHECK(expression) require((expression), #expression)

/** @brief Exercise a normal application thread under the inherited filter.
 * @param identity Pointer to the process identity expected by the caller.
 * @return The borrowed argument after checking thread/process identity. */
static void *thread_entry(void *identity)
{
    CHECK(getpid() == *(pid_t *)identity);
    CHECK(syscall(SYS_gettid) != getpid());
    return identity;
}

/** @brief Verify the actual launcher-installed seccomp filter and ordinary threads.
 * @param argc Native argument count, optionally selecting a launcher fixture.
 * @param argv Native arguments. --ignore-sigchld execs the remaining command.
 * @return Zero only after every expected denial and allowed operation succeeds. */
int main(int argc, char **argv)
{
    if (argc > 1) {
        CHECK(argc >= 3 && !strcmp(argv[1], "--ignore-sigchld"));
        CHECK(signal(SIGCHLD, SIG_IGN) != SIG_ERR);
        execv(argv[2], argv + 2);
        CHECK(false);
    }
    CHECK(getpid() > 1 && getppid() == 1);
    CHECK(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1);
    CHECK(prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 2);
    const long denied[] = {SYS_mount, SYS_umount2, SYS_pivot_root, SYS_chroot,
        SYS_unshare, SYS_setns, SYS_fsopen, SYS_fsconfig, SYS_fsmount,
        SYS_move_mount, SYS_open_tree, SYS_mount_setattr, SYS_ptrace,
        SYS_process_vm_readv, SYS_process_vm_writev, SYS_pidfd_getfd,
        SYS_open_by_handle_at, SYS_bpf, SYS_perf_event_open, SYS_io_uring_setup,
        SYS_userfaultfd, SYS_fanotify_init, SYS_init_module, SYS_finit_module,
        SYS_delete_module, SYS_reboot, SYS_keyctl, SYS_add_key, SYS_request_key};
    for (size_t i = 0; i < sizeof(denied) / sizeof(denied[0]); ++i) {
        errno = 0;
        CHECK(syscall(denied[i], 0, 0, 0, 0, 0, 0) == -1 && errno == EPERM);
    }
    CHECK(syscall(SYS_clone3, 0, 0) == -1 && errno == ENOSYS);
    CHECK(syscall(SYS_getpid | 0x40000000) == -1 && errno == ENOSYS);
    const unsigned long flags[] = {CLONE_NEWUSER, CLONE_NEWNS, CLONE_NEWPID,
        CLONE_NEWNET, CLONE_NEWIPC, CLONE_NEWUTS, CLONE_NEWCGROUP};
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i)
        CHECK(syscall(SYS_clone, flags[i] | SIGCHLD, 0, 0, 0, 0) == -1 && errno == EPERM);
    CHECK(syscall(SYS_ioctl, -1, 0x5412, 0) == -1 && errno == EPERM);
    CHECK(syscall(SYS_ioctl, -1, 0x541c, 0) == -1 && errno == EPERM);
    CHECK(syscall(SYS_ioctl, -1, 0, 0) == -1 && errno == EBADF);
    pthread_t thread;
    pid_t identity = getpid();
    void *result = NULL;
    CHECK(!pthread_create(&thread, NULL, thread_entry, &identity));
    CHECK(!pthread_join(thread, &result) && result == &identity);
    int shared = shm_open("/reliefos-sandbox-probe", O_CREAT | O_EXCL | O_RDWR, 0600);
    CHECK(shared >= 0 && !ftruncate(shared, 4096));
    int *mapping = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, shared, 0);
    CHECK(mapping != MAP_FAILED && !close(shared));
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        *mapping = 37;
        _exit(0);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(*mapping == 37 && !munmap(mapping, 4096) && !shm_unlink("/reliefos-sandbox-probe"));
    puts("[sandbox-probe] ALL PASS syscall denials, clone flags, x32, ioctl, pthread and POSIX shmem");
    return 0;
}
