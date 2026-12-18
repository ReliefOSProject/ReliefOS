/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include <alpm.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

/** @brief Require a real libalpm sandbox result with its errno diagnostic.
 * @param condition Required condition. @param expression Human-readable assertion. */
static void require(bool condition, const char *expression)
{
    if (condition) return;
    fprintf(stderr, "[sandbox-alpm] FAIL %s errno=%d (%s)\n", expression, errno, strerror(errno));
    exit(1);
}
#define CHECK(expression) require((expression), #expression)

/** @brief Construct a fixture path with checked capacity.
 * @param out Writable PATH_MAX buffer. @param directory Existing owned directory.
 * @param leaf Constant fixture name. */
static void path_join(char *out, const char *directory, const char *leaf)
{
    int length = snprintf(out, PATH_MAX, "%s/%s", directory, leaf);
    CHECK(length > 0 && length < PATH_MAX);
}

/** @brief Preserve libalpm sandbox diagnostics on the dedicated guest console.
 * @param context Unused callback state. @param level Native severity.
 * @param format Library-owned format string. @param arguments Borrowed arguments. */
static void log_message(void *context, alpm_loglevel_t level, const char *format, va_list arguments)
{
    (void)context;
    (void)level;
    fputs("[sandbox-alpm] ", stderr);
    vfprintf(stderr, format, arguments);
}

/** @brief Exercise the production pacman library with real privilege dropping.
 * @param argc Requires download directory, writable outside directory, DB and user.
 * @param argv Dedicated disposable fixture paths and an existing test identity.
 * @return Zero only after filesystem, syscall and identity isolation pass. */
int main(int argc, char **argv)
{
    CHECK(argc == 5 && getuid() == 0);
    struct passwd *account = getpwnam(argv[4]);
    CHECK(account && account->pw_uid != 0 && account->pw_gid != 0);
    uid_t uid = account->pw_uid;
    gid_t gid = account->pw_gid;
    alpm_errno_t error;
    alpm_handle_t *handle = alpm_initialize("/", argv[3], &error);
    if (!handle) fprintf(stderr, "[sandbox-alpm] initialize: %s\n", alpm_strerror(error));
    CHECK(handle);
    CHECK(!alpm_option_set_logcb(handle, log_message, NULL));
    CHECK(!alpm_sandbox_setup_child(handle, argv[4], argv[1], true));
    CHECK(getuid() == uid && geteuid() == uid && getgid() == gid && getegid() == gid);
    CHECK(getgroups(0, NULL) == 0);
    CHECK(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1);
    CHECK(prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 2);
    char allowed[PATH_MAX], moved[PATH_MAX], outside[PATH_MAX], existing[PATH_MAX];
    path_join(allowed, argv[1], "package.part");
    path_join(moved, argv[1], "package.pkg");
    path_join(outside, argv[2], "denied");
    path_join(existing, argv[2], "existing");
    int fd = open(allowed, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    CHECK(fd >= 0 && write(fd, "package", 7) == 7);
    CHECK(!ftruncate(fd, 4) && !fsync(fd) && !close(fd));
    CHECK(!rename(allowed, moved));
    CHECK(open(outside, O_WRONLY | O_CREAT, 0600) == -1 && errno == EACCES);
    CHECK(open(existing, O_WRONLY) == -1 && errno == EACCES);
    CHECK(truncate(existing, 0) == -1 && errno == EACCES);
    CHECK(rename(moved, outside) == -1 && (errno == EACCES || errno == EXDEV));
    fd = open("/etc/passwd", O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0 && !close(fd));
    CHECK(syscall(SYS_mount, 0, 0, 0, 0, 0) == -1 && errno == EPERM);
    char *const command[] = {"/usr/bin/busybox", "true", NULL};
    CHECK(execv(command[0], command) == -1 && errno == EACCES);
    CHECK(!unlink(moved));
    CHECK(!alpm_release(handle));
    puts("[sandbox-alpm] ALL PASS real libalpm identity, filesystem and seccomp");
    return 0;
}
