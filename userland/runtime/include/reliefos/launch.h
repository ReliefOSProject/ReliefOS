#ifndef RELIEFOS_LAUNCH_H
#define RELIEFOS_LAUNCH_H

#include <stdint.h>

#define RELIEFOS_LAUNCH_MAX_ARGS 8U

#define RELIEFOS_LAUNCH_ERR_EMPTY -1001
#define RELIEFOS_LAUNCH_ERR_TOO_MANY_ARGS -1002
#define RELIEFOS_LAUNCH_ERR_UNCLOSED_QUOTE -1003
#define RELIEFOS_LAUNCH_ERR_NOT_FOUND -1004
#define RELIEFOS_LAUNCH_ERR_NO_ASSOCIATION -1005
#define RELIEFOS_LAUNCH_ERR_INVALID_SHORTCUT -1006
#define RELIEFOS_LAUNCH_ERR_SHORTCUT_LOOP -1007
#define RELIEFOS_LAUNCH_ERR_EXISTS -1008
#define RELIEFOS_LAUNCH_ERR_ALREADY_RUNNING -1009
/** Split in place into at most max_args entries including the NULL terminator. */
int reliefos_cmdline_split(char *line, char *argv[], uint32_t max_args);
void reliefos_launch_default_shortcut_name(const char *target_path, char *buffer,
                                         uint32_t capacity);
/* Application shortcuts are standard .desktop files; other paths use POSIX
 * symbolic links. Never overwrite an existing destination. */
int reliefos_launch_create_shortcut(const char *shortcut_path, const char *target_path);
int reliefos_launch_create_shortcut_in_dir(const char *dir_path, const char *target_path,
                                         char *out_path, uint32_t out_capacity);
/* Launch a Desktop Entry through the packaged GLib gio implementation. Field
 * codes, quoting, localization, Path and Terminal are handled by upstream. */
int reliefos_launch_desktop_file(char *const arguments[]);
/** Spawn an executable with the inherited environment; return its pid or a
 * negative error. A name without a slash is looked up on PATH. */
int reliefos_spawn_argv(const char *path, char *const argv[]);
const char *reliefos_launch_error_text(int code);

#endif
