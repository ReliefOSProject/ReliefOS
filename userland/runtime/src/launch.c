/* SPDX-License-Identifier: Apache-2.0 */
#include <reliefos/launch.h>
#include <reliefos/launch_result.h>
#include <errno.h>
#include <spawn.h>
#include <unistd.h>

static int launch_fail(int code)
{
    switch (code) {
    case RELIEFOS_LAUNCH_ERR_EMPTY:
        errno = EINVAL;
        break;
    case RELIEFOS_LAUNCH_ERR_TOO_MANY_ARGS:
        errno = E2BIG;
        break;
    case RELIEFOS_LAUNCH_ERR_UNCLOSED_QUOTE:
        errno = EINVAL;
        break;
    case RELIEFOS_LAUNCH_ERR_NOT_FOUND:
        errno = ENOENT;
        break;
    case RELIEFOS_LAUNCH_ERR_NO_ASSOCIATION:
        errno = ENOSYS;
        break;
    case RELIEFOS_LAUNCH_ERR_INVALID_SHORTCUT:
        errno = EINVAL;
        break;
    case RELIEFOS_LAUNCH_ERR_SHORTCUT_LOOP:
        errno = ELOOP;
        break;
    case RELIEFOS_LAUNCH_ERR_EXISTS:
        errno = EEXIST;
        break;
    case RELIEFOS_LAUNCH_ERR_ALREADY_RUNNING:
        errno = EALREADY;
        break;
    default:
        break;
    }
    return code;
}

/** Spawn through the caller's PATH and environment; report exec errors to the caller. */
int reliefos_spawn_argv(const char *path, char *const argv[])
{
    if (!path || !*path || !argv || !argv[0]) return launch_fail(RELIEFOS_LAUNCH_ERR_EMPTY);
    pid_t pid;
    int result = posix_spawnp(&pid, path, NULL, NULL, argv, environ);
    if (result) { errno = result; return -result; }
    return (int)pid;
}

int reliefos_cmdline_split(char *line, char *argv[], uint32_t max_args)
{
    uint32_t argc = 0;
    char quote = 0;
    char *src;
    char *dst;
    if (!line || !argv || max_args == 0) {
        return launch_fail(RELIEFOS_LAUNCH_ERR_EMPTY);
    }
    src = line;
    while (*src) {
        while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
            ++src;
        }
        if (!*src) {
            break;
        }
        if (argc + 1 >= max_args) {
            argv[0] = 0;
            return launch_fail(RELIEFOS_LAUNCH_ERR_TOO_MANY_ARGS);
        }
        argv[argc++] = src;
        dst = src;
        quote = 0;
        while (*src) {
            if (quote) {
                if (*src == quote) {
                    quote = 0;
                    ++src;
                    continue;
                }
                *dst++ = *src++;
                continue;
            }
            if (*src == '\'' || *src == '"') {
                quote = *src++;
                continue;
            }
            if (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
                break;
            }
            *dst++ = *src++;
        }
        if (quote) {
            argv[0] = 0;
            return launch_fail(RELIEFOS_LAUNCH_ERR_UNCLOSED_QUOTE);
        }
        *dst = 0;
        while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
            *src++ = 0;
        }
    }
    if (argc == 0) {
        argv[0] = 0;
        return launch_fail(RELIEFOS_LAUNCH_ERR_EMPTY);
    }
    argv[argc] = 0;
    return (int)argc;
}

const char *reliefos_launch_error_text(int code)
{
    switch (code) {
    case RELIEFOS_LAUNCH_ERR_EMPTY:
        return "Command line is empty";
    case RELIEFOS_LAUNCH_ERR_TOO_MANY_ARGS:
        return "Too many arguments";
    case RELIEFOS_LAUNCH_ERR_UNCLOSED_QUOTE:
        return "Missing closing quote";
    case RELIEFOS_LAUNCH_ERR_NOT_FOUND:
        return "Program or path not found";
    case RELIEFOS_LAUNCH_ERR_NO_ASSOCIATION:
        return "No file association for this item";
    case RELIEFOS_LAUNCH_ERR_INVALID_SHORTCUT:
        return "Invalid shortcut";
    case RELIEFOS_LAUNCH_ERR_SHORTCUT_LOOP:
        return "Shortcut loop detected";
    case RELIEFOS_LAUNCH_ERR_EXISTS:
        return "Shortcut already exists";
    case RELIEFOS_LAUNCH_ERR_ALREADY_RUNNING:
        return "Desktop is already running";
    default:
        return "Launch failed";
    }
}

int reliefos_launch_is_error(int result)
{
    return result <= RELIEFOS_LAUNCH_ERR_EMPTY && result >= RELIEFOS_LAUNCH_ERR_ALREADY_RUNNING;
}

int reliefos_launch_error_kind(int result)
{
    return reliefos_launch_is_error(result) ? result : 0;
}

int reliefos_launch_errno(int result)
{
    (void)reliefos_launch_error_kind(result);
    switch (result) {
    case LAUNCH_RESULT_EMPTY:
    case LAUNCH_RESULT_UNCLOSED_QUOTE:
    case LAUNCH_RESULT_INVALID_SHORTCUT:
        return EINVAL;
    case LAUNCH_RESULT_TOO_MANY_ARGS:
        return E2BIG;
    case LAUNCH_RESULT_NOT_FOUND:
        return ENOENT;
    case LAUNCH_RESULT_NO_ASSOCIATION:
        return ENOSYS;
    case LAUNCH_RESULT_SHORTCUT_LOOP:
        return ELOOP;
    case LAUNCH_RESULT_EXISTS:
        return EEXIST;
    case LAUNCH_RESULT_ALREADY_RUNNING:
        return EALREADY;
    default:
        return result < 0 ? -result : 0;
    }
}
