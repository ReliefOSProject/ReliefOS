/* SPDX-License-Identifier: Apache-2.0 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <linux/securebits.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define FS_ALL ((LANDLOCK_ACCESS_FS_TRUNCATE << 1) - 1)
#define FS_READ (LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_EXECUTE)
#define MAX_BINDS 128

struct binding {
    char path[PATH_MAX];
    int fd;
    bool directory, writable, device;
};
static struct binding bindings[MAX_BINDS];
static size_t binding_count;
static volatile sig_atomic_t signal_target;
static sigset_t relay_mask;
static const int relay_signals[] = {SIGHUP, SIGINT, SIGQUIT, SIGTERM};
static char root_mountpoint[96];
static bool monitor_owns_mountpoint;

/** @brief Remove the monitor's empty host directory after success or setup failure. */
static void cleanup_mountpoint(void)
{
    if (monitor_owns_mountpoint && rmdir(root_mountpoint) && errno != ENOENT)
        fprintf(stderr, "reliefos-sandbox: cleanup %s: %s\n", root_mountpoint, strerror(errno));
}

/** @brief Report a setup error and terminate before executing application code.
 * @param operation Failed operation or path. This function does not return. */
static void fail(const char *operation)
{
    fprintf(stderr, "reliefos-sandbox: %s: %s\n", operation, strerror(errno));
    exit(125);
}

/** @brief Preserve ordinary standard streams and fill closed entries before opening grants. */
static void prepare_standard_streams(void)
{
    for (int fd = 0; fd < 3; ++fd) {
        int flags = fcntl(fd, F_GETFL);
        if (flags < 0) {
            if (errno != EBADF) fail("standard descriptor flags");
            if (open("/dev/null", O_RDWR) != fd) fail("standard descriptor initialization");
            continue;
        }
        struct stat status;
        if (fstat(fd, &status)) fail("standard descriptor metadata");
        if (S_ISDIR(status.st_mode) || (flags & O_PATH)) {
            errno = EINVAL;
            fail("directory or O_PATH standard descriptor");
        }
    }
}

/** @brief Retain an inode before namespace changes and stage its destination.
 * @param path Absolute destination and source. @param writable Permit writes.
 * @param optional Skip absent default configuration. @param device Admit a standard device. */
static void add_binding(const char *path, bool writable, bool optional, bool device)
{
    if (binding_count == MAX_BINDS) { errno = E2BIG; fail("too many bindings"); }
    struct binding *entry = &bindings[binding_count];
    if (path[0] != '/' || strlen(path) >= sizeof(entry->path)) { errno = EINVAL; fail(path); }
    strcpy(entry->path, path);
    entry->fd = open(path, O_PATH | O_CLOEXEC);
    if (entry->fd < 0) {
        if (optional && errno == ENOENT) return;
        fail(path);
    }
    struct stat status;
    if (fstat(entry->fd, &status)) fail(path);
    if (!S_ISDIR(status.st_mode) && !S_ISREG(status.st_mode) && !(device && S_ISCHR(status.st_mode))) {
        errno = EINVAL;
        fail(path);
    }
    entry->directory = S_ISDIR(status.st_mode);
    entry->writable = writable;
    entry->device = device;
    ++binding_count;
}

/** @brief Repin sources in the cloned mount namespace while checking original inode identity.
 * procfs fd binds require mounts attached to the caller's current mount namespace.
 * Identity checks reject a replaced source before any application is executed. */
static void refresh_binding_sources(void)
{
    for (size_t i = 0; i < binding_count; ++i) {
        struct binding *entry = &bindings[i];
        struct stat original, current;
        int fd = open(entry->path, O_PATH | O_CLOEXEC);
        if (fd < 0 || fstat(entry->fd, &original) || fstat(fd, &current)) fail(entry->path);
        if (original.st_dev != current.st_dev || original.st_ino != current.st_ino ||
            (original.st_mode & S_IFMT) != (current.st_mode & S_IFMT)) {
            errno = ESTALE;
            fail("binding source replaced");
        }
        if (close(entry->fd)) fail("binding source close");
        entry->fd = fd;
    }
}

/** @brief Write one namespace map using a complete checked write.
 * @param path procfs mapping file. @param value Trusted map text. */
static void write_mapping(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) fail(path);
    size_t length = strlen(value);
    if (write(fd, value, length) != (ssize_t)length) fail(path);
    if (close(fd)) fail(path);
}

/** @brief Create private user credentials with the invoking host identity mapped to zero. */
static void user_namespace(void)
{
    uid_t uid = getuid();
    gid_t gid = getgid();
    if (uid != geteuid() || gid != getegid()) { errno = EPERM; fail("elevated launcher"); }
    if (unshare(CLONE_NEWUSER)) fail("unshare user namespace");
    char mapping[96];
    snprintf(mapping, sizeof(mapping), "0 %lu 1\n", (unsigned long)uid);
    write_mapping("/proc/self/uid_map", mapping);
    write_mapping("/proc/self/setgroups", "deny");
    snprintf(mapping, sizeof(mapping), "0 %lu 1\n", (unsigned long)gid);
    write_mapping("/proc/self/gid_map", mapping);
}

/** @brief Create an empty destination under the new tmpfs with no symlink traversal.
 * @param path Relative path under the current staging root. @param directory Create a directory. */
static void destination(const char *path, bool directory)
{
    char buffer[PATH_MAX];
    if (!*path || strlen(path) >= sizeof(buffer)) { errno = EINVAL; fail(path); }
    strcpy(buffer, path);
    for (char *part = buffer; ; ++part) {
        if (*part != '/' && *part) continue;
        bool end = !*part;
        *part = 0;
        if (*buffer) {
            if (!end || directory) {
                if (mkdir(buffer, 0755) && errno != EEXIST) fail(buffer);
                struct stat status;
                if (lstat(buffer, &status) || !S_ISDIR(status.st_mode)) { errno = ENOTDIR; fail(buffer); }
            } else {
                int fd = open(buffer, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
                if (fd < 0 && errno != EEXIST) fail(buffer);
                if (fd >= 0 && close(fd)) fail(buffer);
                struct stat status;
                if (lstat(buffer, &status) || !S_ISREG(status.st_mode)) { errno = EINVAL; fail(buffer); }
            }
        }
        if (end) break;
        *part = '/';
    }
}

/** @brief Attach a retained inode and enforce per-mount read-only, nosuid and nodev flags.
 * @param entry Retained source. Nonrecursive binds exclude source submounts. */
static void bind_inode(const struct binding *entry)
{
    const char *target = entry->path + 1;
    destination(target, entry->directory);
    char source[96];
    snprintf(source, sizeof(source), "/proc/self/fd/%d", entry->fd);
    if (mount(source, target, NULL, MS_BIND, NULL)) fail(entry->path);
    unsigned long flags = MS_BIND | MS_REMOUNT | MS_NOSUID;
    if (!entry->writable) flags |= MS_RDONLY;
    if (!entry->device) flags |= MS_NODEV;
    if (mount(NULL, target, NULL, flags, NULL)) fail("bind mount flags");
}

/** @brief Build a private root before confinement, keeping host paths out of the new tree.
 * @param root Owned temporary mountpoint. @param network Share the caller's network when requested. */
static void filesystem(const char *root, bool network)
{
    int flags = CLONE_NEWNS | CLONE_NEWIPC | CLONE_NEWUTS;
    if (!network) flags |= CLONE_NEWNET;
    if (unshare(flags)) fail("unshare application namespaces");
    if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) fail("private mount propagation");
    refresh_binding_sources();
    if (mount("tmpfs", root, "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755")) fail("private root");
    if (chdir(root)) fail("staging root");
    for (size_t i = 0; i < binding_count; ++i) bind_inode(&bindings[i]);
    destination("proc", true);
    destination("dev", true);
    destination("dev/shm", true);
    destination("sys", true);
    destination("tmp", true);
    destination("run/user/0", true);
    destination("home/sandbox", true);
    if (chmod("tmp", 01777) || chmod("dev/shm", 01777) ||
        chmod("run/user/0", 0700) || chmod("home/sandbox", 0700)) fail("private directory modes");
    if (symlink("usr/bin", "bin") || symlink("usr/bin", "sbin") ||
        symlink("usr/lib", "lib") || symlink("usr/lib", "lib64") ||
        symlink("/proc/self/fd", "dev/fd") ||
        symlink("/proc/self/fd/0", "dev/stdin") || symlink("/proc/self/fd/1", "dev/stdout") ||
        symlink("/proc/self/fd/2", "dev/stderr")) fail("merged-usr links");
    if (mount("proc", "proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL)) fail("private procfs");
    if (mount(NULL, "proc", NULL, MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL)) fail("read-only procfs");
    if (sethostname("sandbox", 7)) fail("private hostname");
    if (chroot(".") || chdir("/home/sandbox")) fail("private root entry");
}

/** @brief Drop all capability sets and prevent privileged exec transitions. */
static void drop_capabilities(void)
{
    for (int capability = 0; capability < 64; ++capability)
        if (prctl(PR_CAPBSET_DROP, capability, 0, 0, 0) && errno != EINVAL) fail("capability bounding set");
    if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0)) fail("ambient capabilities");
    if (prctl(PR_SET_SECUREBITS, SECBIT_NOROOT | SECBIT_NOROOT_LOCKED |
              SECBIT_NO_SETUID_FIXUP | SECBIT_NO_SETUID_FIXUP_LOCKED, 0, 0, 0)) fail("securebits");
    struct __user_cap_header_struct header = {.version = _LINUX_CAPABILITY_VERSION_3};
    struct __user_cap_data_struct capabilities[2] = {{0}};
    if (syscall(SYS_capset, &header, capabilities)) fail("capset");
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) fail("no_new_privs");
}

/** @brief Add one actual path to the immutable application filesystem policy.
 * @param ruleset Ruleset descriptor. @param path In-sandbox path. @param rights Allowed access. */
static void landlock_grant(int ruleset, const char *path, uint64_t rights)
{
    int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) fail(path);
    struct stat status;
    if (fstat(fd, &status)) fail(path);
    if (!S_ISDIR(status.st_mode))
        rights &= LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE |
                  LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_TRUNCATE;
    struct landlock_path_beneath_attr rule = {.allowed_access = rights, .parent_fd = fd};
    if (syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0)) fail("Landlock path rule");
    if (close(fd)) fail(path);
}

/** @brief Apply ABI 3 filesystem confinement after all mount operations have completed. */
static void landlock_policy(void)
{
    long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 3) { errno = EOPNOTSUPP; fail("Landlock ABI 3 required"); }
    struct landlock_ruleset_attr attributes = {.handled_access_fs = FS_ALL};
    int fd = syscall(SYS_landlock_create_ruleset, &attributes, sizeof(uint64_t), 0);
    if (fd < 0) fail("Landlock ruleset");
    landlock_grant(fd, "/", FS_READ);
    landlock_grant(fd, "/tmp", FS_ALL);
    landlock_grant(fd, "/dev/shm", FS_ALL);
    landlock_grant(fd, "/run", FS_ALL);
    landlock_grant(fd, "/home/sandbox", FS_ALL);
    for (size_t i = 0; i < binding_count; ++i)
        if (bindings[i].writable) landlock_grant(fd, bindings[i].path, FS_ALL);
    if (syscall(SYS_landlock_restrict_self, fd, 0)) fail("Landlock restrict");
    if (close(fd)) fail("Landlock ruleset close");
}

/** @brief Close inherited descriptors, requiring complete fallback enumeration.
 * Only the explicit standard streams survive. An enumeration error aborts setup. */
static void close_descriptors(void)
{
    if (!syscall(SYS_close_range, 3u, ~0u, 0)) return;
    if (errno != ENOSYS && errno != EINVAL) fail("close_range");
    DIR *directory = opendir("/proc/self/fd");
    if (!directory) fail("descriptor directory");
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            if (errno) fail("descriptor directory read");
            break;
        }
        char *end;
        long fd = strtol(entry->d_name, &end, 10);
        if (*end || fd < 3 || fd > INT_MAX || fd == dirfd(directory)) continue;
        if (close((int)fd) && errno != EBADF) fail("inherited descriptor close");
    }
    if (closedir(directory)) fail("descriptor directory close");
}

#define DENY(nr) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_##nr, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)
/** @brief Install an architecture-checked filter that preserves ordinary application syscalls. */
static void seccomp_policy(void)
{
    struct sock_filter instructions[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x40000000, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),
        DENY(mount), DENY(umount2), DENY(pivot_root), DENY(chroot), DENY(unshare), DENY(setns),
        DENY(fsopen), DENY(fsconfig), DENY(fsmount), DENY(move_mount), DENY(open_tree), DENY(mount_setattr),
        DENY(ptrace), DENY(process_vm_readv), DENY(process_vm_writev), DENY(pidfd_getfd),
        DENY(open_by_handle_at), DENY(name_to_handle_at), DENY(bpf), DENY(perf_event_open),
        DENY(io_uring_setup), DENY(userfaultfd), DENY(fanotify_init),
        DENY(init_module), DENY(finit_module), DENY(delete_module), DENY(kexec_load), DENY(kexec_file_load),
        DENY(reboot), DENY(swapon), DENY(swapoff), DENY(quotactl), DENY(syslog),
        DENY(iopl), DENY(ioperm), DENY(keyctl), DENY(add_key), DENY(request_key),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone3, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID |
                 CLONE_NEWNET | CLONE_NEWIPC | CLONE_NEWUTS | CLONE_NEWCGROUP, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_ioctl, 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1])),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x5412, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x541c, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program = {.len = sizeof(instructions) / sizeof(instructions[0]), .filter = instructions};
    if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program)) fail("seccomp filter");
}
#undef DENY

/** @brief Forward terminal and termination signals to the owned sandbox or its descendants.
 * @param signal Signal received by the monitor or namespace reaper. */
static void relay(int signal)
{
    if (signal_target) kill(signal_target, signal);
}

/** @brief Restore child reaping, block relay signals and install inherited handlers before fork. */
static void install_relay(void)
{
    struct sigaction children = {.sa_handler = SIG_DFL};
    if (sigemptyset(&children.sa_mask) || sigaction(SIGCHLD, &children, NULL))
        fail("child reaping disposition");
    sigemptyset(&relay_mask);
    for (size_t i = 0; i < sizeof(relay_signals) / sizeof(relay_signals[0]); ++i)
        if (sigaddset(&relay_mask, relay_signals[i])) fail("relay signal set");
    if (sigprocmask(SIG_BLOCK, &relay_mask, NULL)) fail("block startup signals");
    struct sigaction action = {.sa_handler = relay, .sa_mask = relay_mask};
    for (size_t i = 0; i < sizeof(relay_signals) / sizeof(relay_signals[0]); ++i)
        if (sigaction(relay_signals[i], &action, NULL)) fail("signal relay");
}

/** @brief Wait without releasing the child's PID until relay signals are blocked.
 * @param child Owned child process identifier.
 * @return Native wait status. Leaves relay signals blocked for final cleanup. */
static int wait_for_child(pid_t child)
{
    siginfo_t information;
    int result;
    do {
        result = waitid(P_PID, child, &information, WEXITED | WNOWAIT);
    } while (result < 0 && errno == EINTR);
    if (result < 0) fail("child exit observation");
    if (sigprocmask(SIG_BLOCK, &relay_mask, NULL)) fail("block completed child relay");
    signal_target = 0;
    int status;
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited != child) fail("child reap");
    return status;
}

/** @brief Reap the application and its descendants and return the application's exit status.
 * @param command Null-terminated in-sandbox argv. @return Shell-compatible status. */
static int run_application(char **command)
{
    pid_t child = fork();
    if (child < 0) fail("application fork");
    if (!child) {
        struct sigaction action = {.sa_handler = SIG_DFL};
        sigemptyset(&action.sa_mask);
        for (size_t i = 0; i < sizeof(relay_signals) / sizeof(relay_signals[0]); ++i)
            if (sigaction(relay_signals[i], &action, NULL)) fail("application signals");
        sigset_t empty;
        sigemptyset(&empty);
        if (sigprocmask(SIG_SETMASK, &empty, NULL)) fail("application signal mask");
        execvp(command[0], command);
        fail(command[0]);
    }
    signal_target = -1;
    if (sigprocmask(SIG_UNBLOCK, &relay_mask, NULL)) fail("application relay mask");
    int status = wait_for_child(child);
    pid_t result;
    kill(-1, SIGKILL);
    do { result = waitpid(-1, NULL, 0); } while (result > 0 || (result < 0 && errno == EINTR));
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

/** @brief Compare canonical paths at a directory component boundary.
 * @param path Canonical absolute candidate. @param parent Canonical absolute root.
 * @return Whether path equals parent or descends from it. */
static bool path_beneath(const char *path, const char *parent)
{
    size_t length = strlen(parent);
    return !strncmp(path, parent, length) && (!path[length] || path[length] == '/');
}

/** @brief Reject reserved roots and overlapping mounts before any filesystem changes.
 * @param path Canonical absolute grant path. */
static void validate_grant(const char *path)
{
    const char *reserved[] = {"/usr", "/proc", "/dev", "/sys"};
    if (!strcmp(path, "/") || !strcmp(path, "/tmp") || !strcmp(path, "/run") ||
        path_beneath("/home/sandbox", path)) {
        errno = EINVAL;
        fail("reserved grant path");
    }
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i) {
        if (path_beneath(path, reserved[i])) {
            errno = EINVAL;
            fail("reserved grant path");
        }
    }
    for (size_t i = 0; i < binding_count; ++i) {
        if (path_beneath(path, bindings[i].path) || path_beneath(bindings[i].path, path)) {
            errno = EINVAL;
            fail("overlapping grant paths");
        }
    }
}

/** @brief Print supported launch options.
 * @param stream Usage destination. */
static void usage(FILE *stream)
{
    fputs("Usage: reliefos-sandbox [--ro PATH] [--rw PATH] [--network] [--chdir PATH] -- COMMAND [ARG...]\n"
          "Private home, temporary files, PID/IPC/UTS/mount/user namespaces and offline networking.\n"
          "PATH must exist. Grants are nonrecursive mounts at their canonical absolute paths.\n"
          "Required isolation failures return 125. Application exit status is preserved.\n", stream);
}

/** @brief Launch one application with explicit paths and irreversible Linux security boundaries.
 * @param argc Native argument count. @param argv Native arguments.
 * @return Application exit status or 125 on setup failure. */
int main(int argc, char **argv)
{
    prepare_standard_streams();
    bool network = false;
    const char *working_directory = "/home/sandbox";
    const char *term_value = getenv("TERM");
    char *term = term_value ? strdup(term_value) : NULL;
    add_binding("/usr", false, false, false);
    const char *configuration[] = {"/etc/ld.so.cache", "/etc/ld.so.conf", "/etc/nsswitch.conf",
        "/etc/passwd", "/etc/group", "/etc/hosts", "/etc/resolv.conf", "/etc/localtime",
        "/etc/fonts", "/etc/ssl/certs"};
    for (size_t i = 0; i < sizeof(configuration) / sizeof(configuration[0]); ++i)
        add_binding(configuration[i], false, true, false);
    const char *devices[] = {"/dev/null", "/dev/zero", "/dev/random", "/dev/urandom"};
    for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); ++i)
        add_binding(devices[i], true, false, true);
    int argument = 1;
    for (; argument < argc; ++argument) {
        if (!strcmp(argv[argument], "--")) { ++argument; break; }
        if (!strcmp(argv[argument], "--help")) { usage(stdout); return 0; }
        if (!strcmp(argv[argument], "--network")) { network = true; continue; }
        if (!strcmp(argv[argument], "--chdir") && argument + 1 < argc) {
            working_directory = argv[++argument];
            continue;
        }
        bool writable = !strcmp(argv[argument], "--rw");
        if ((writable || !strcmp(argv[argument], "--ro")) && argument + 1 < argc) {
            char *path = realpath(argv[++argument], NULL);
            if (!path) fail(argv[argument]);
            validate_grant(path);
            add_binding(path, writable, false, false);
            free(path);
            continue;
        }
        usage(stderr);
        return 125;
    }
    if (argument == argc) { usage(stderr); return 125; }
    if (working_directory[0] != '/') { errno = EINVAL; fail("absolute working directory required"); }
    install_relay();
    umask(077);
    snprintf(root_mountpoint, sizeof(root_mountpoint), "/tmp/reliefos-sandbox-%ld-XXXXXX", (long)getpid());
    if (!mkdtemp(root_mountpoint)) fail("temporary mountpoint");
    monitor_owns_mountpoint = true;
    if (atexit(cleanup_mountpoint)) { errno = ENOMEM; fail("cleanup registration"); }
    user_namespace();
    if (unshare(CLONE_NEWPID)) fail("unshare PID namespace");
    int lifeline[2];
    if (pipe2(lifeline, O_CLOEXEC)) fail("parent lifeline");
    pid_t child = fork();
    if (child < 0) fail("sandbox fork");
    if (!child) {
        monitor_owns_mountpoint = false;
        close(lifeline[1]);
        if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0)) fail("parent death signal");
        struct pollfd parent = {.fd = lifeline[0], .events = POLLIN};
        if (poll(&parent, 1, 0) < 0 || (parent.revents & POLLHUP)) _exit(125);
        if (setsid() < 0) fail("sandbox session");
        filesystem(root_mountpoint, network);
        drop_capabilities();
        landlock_policy();
        close_descriptors();
        if (clearenv() || setenv("PATH", "/usr/bin", 1) || setenv("HOME", "/home/sandbox", 1) ||
            setenv("USER", "sandbox", 1) || setenv("LOGNAME", "sandbox", 1) ||
            setenv("TMPDIR", "/tmp", 1) || setenv("XDG_RUNTIME_DIR", "/run/user/0", 1) ||
            setenv("LANG", "C.UTF-8", 1) || (term && setenv("TERM", term, 1))) fail("clean environment");
        if (chdir(working_directory)) fail("working directory");
        seccomp_policy();
        _exit(run_application(argv + argument));
    }
    signal_target = child;
    close(lifeline[0]);
    if (sigprocmask(SIG_UNBLOCK, &relay_mask, NULL)) fail("monitor relay mask");
    int status = wait_for_child(child);
    close(lifeline[1]);
    for (size_t i = 0; i < binding_count; ++i) close(bindings[i].fd);
    free(term);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
