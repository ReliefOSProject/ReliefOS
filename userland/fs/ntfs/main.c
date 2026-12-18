/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "ntfs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/**
 * @brief Parse a decimal desktop UID or GID, excluding the unspecified ID.
 * @param text NUL-terminated decimal digits.
 * @param id Receives a representable Linux ID on success.
 * @return True for a valid ID.
 */
static bool parse_id(const char *text, uint32_t *id)
{
    if (!*text || text[strspn(text, "0123456789")])
        return false;
    errno = 0;
    unsigned long value = strtoul(text, NULL, 10);
    if (errno || value >= UINT32_MAX)
        return false;
    *id = (uint32_t)value;
    return true;
}

/**
 * @brief Mount NTFS and report mount failure, or the final I/O error in foreground mode.
 * @param argc Argument count.
 * @param argv Program, mount options, device or descriptor path, and mountpoint.
 * @return Zero on success, two for usage, or a negative errno as positive exit status.
 */
int main(int argc, char **argv)
{
    struct ntfs_volume volume;
    const char *device = NULL, *mountpoint = NULL;
    char *canonical_mountpoint;
    bool foreground = false;
    uint32_t uid = UINT32_MAX, gid = UINT32_MAX;
    struct ntfs_mount_options options = {0};
    int error, closed;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f"))
            foreground = true;
        else if (!strcmp(argv[i], "--readonly") || !strcmp(argv[i], "-r"))
            options.readonly = true;
        else if (!strncmp(argv[i], "--uid=", 6)) {
            if (!parse_id(argv[i] + 6, &uid))
                goto usage;
        } else if (!strncmp(argv[i], "--gid=", 6)) {
            if (!parse_id(argv[i] + 6, &gid))
                goto usage;
        } else if (argv[i][0] == '-' || mountpoint)
            goto usage;
        else if (!device)
            device = argv[i];
        else
            mountpoint = argv[i];
    }
    if (!device || !mountpoint || (uid == UINT32_MAX) != (gid == UINT32_MAX))
        goto usage;
    if (uid != UINT32_MAX) {
        if (!options.readonly)
            goto usage;
        options.desktop = true;
        options.uid = uid;
        options.gid = gid;
    }
    canonical_mountpoint = realpath(mountpoint, NULL);
    if (!canonical_mountpoint)
        error = -errno;
    else
        error = ntfs_volume_open(&volume, device, &options);
    if (!error) {
        error = ntfs_fuse_run(&volume, canonical_mountpoint, foreground);
        closed = ntfs_volume_close(&volume);
        if (!error)
            error = closed;
    }
    if (error)
        fprintf(stderr, "[reliefos-ntfs] session rc=%d error=%s\n", error, strerror(-error));
    free(canonical_mountpoint);
    return error < -125 ? EIO : -error;

usage:
    fprintf(stderr, "usage: reliefos-ntfs [-f] [--readonly [--uid=UID --gid=GID]] DEVICE MOUNTPOINT\n");
    return 2;
}
