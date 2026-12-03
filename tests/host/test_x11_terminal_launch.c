#include <reliefos/launch.h>

#include <assert.h>
#include <errno.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char literal_argument[] = "space ; $(literal)";
static const char *terminal_file;
static int launches;
static int spawn_error;

int __wrap_posix_spawnp(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                        const posix_spawnattr_t *attributes, char *const argv[], char *const envp[])
{
    assert(!actions && !attributes && envp == environ);
    assert(!strcmp(path, "/usr/bin/gio") && !strcmp(argv[0], path));
    assert(!strcmp(argv[1], "launch") && !strcmp(argv[2], terminal_file));
    assert(!strcmp(argv[3], literal_argument) && !argv[4]);
    ++launches;
    *pid = 1234;
    return spawn_error;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    char *canonical = realpath(argv[1], NULL);
    assert(canonical);
    terminal_file = canonical;
    char literal[sizeof(literal_argument)];
    memcpy(literal, literal_argument, sizeof(literal));
    char *arguments[] = {argv[1], literal, NULL};
    assert(reliefos_launch_desktop_file(arguments) == 1234 && launches == 1);

    spawn_error = EACCES;
    assert(reliefos_launch_desktop_file(arguments) == -EACCES && launches == 2);

    char *too_many[RELIEFOS_LAUNCH_MAX_ARGS + 2] = {argv[1]};
    for (unsigned i = 1; i <= RELIEFOS_LAUNCH_MAX_ARGS; ++i) too_many[i] = literal;
    assert(reliefos_launch_desktop_file(too_many) == -E2BIG && launches == 2);
    free(canonical);
    return 0;
}
