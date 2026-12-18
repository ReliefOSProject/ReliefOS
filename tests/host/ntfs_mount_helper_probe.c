/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <reliefos/blockdev.h>

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *device = argv[1];
    int fd = open(device, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { perror("fixture open"); return 1; }
    int result = reliefos_block_mount_ntfs_readonly(fd, "/mnt", 1000, 1000);
    if (result) { fprintf(stderr, "helper mount: %s\n", strerror(-result)); return 1; }
    close(fd);
    struct stat status;
    assert(stat("/mnt/seed.txt", &status) == 0 && status.st_uid == 1000);
    assert(umount("/mnt") == 0);
    return 0;
}
