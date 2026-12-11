/* SPDX-License-Identifier: Apache-2.0 */
#define _DEFAULT_SOURCE
#include "ventoy-map.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <linux/mount.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define TABLE_PATH "/sys/firmware/acpi/tables/VTOY"
#define FIRST_VOLUME_DESCRIPTOR 16u
#define MAX_VOLUME_DESCRIPTORS 32u
#define RETRY_LATER 2

static int pread_all(int fd, void *buffer, size_t length, uint64_t offset)
{
    uint8_t *out = buffer;
    while (length) {
        ssize_t count = pread(fd, out, length, (off_t)offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            if (!count) errno = EIO;
            return -1;
        }
        offset += count;
        out += count;
        length -= count;
    }
    return 0;
}

static struct ventoy_map *load_map(void)
{
    int fd = open(TABLE_PATH, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct ventoy_map *map = NULL;
    unsigned char header[VENTOY_TABLE_HEADER_SIZE];
    if (!pread_all(fd, header, sizeof(header), 0)) {
        uint32_t size = ventoy_table_size(header);
        if (size) {
            void *table = malloc(size);
            if (table) {
                if (!pread_all(fd, table, size, 0)) map = ventoy_map_parse(table, size);
                free(table);
            }
        } else {
            errno = EINVAL;
        }
    }
    int error = errno;
    close(fd);
    errno = error;
    return map;
}

static bool matches_disk(int fd, const struct ventoy_map *map)
{
    unsigned char mbr[VENTOY_DISK_SECTOR_SIZE];
    uint64_t size;
    int block_size;
    return !ioctl(fd, BLKGETSIZE64, &size) && size == map->disk_bytes &&
           !ioctl(fd, BLKSSZGET, &block_size) && block_size == VENTOY_DISK_SECTOR_SIZE &&
           !pread_all(fd, mbr, sizeof(mbr), 0) && mbr[510] == 0x55 && mbr[511] == 0xaa &&
           !memcmp(mbr + 0x180, map->disk_guid, sizeof(map->disk_guid)) &&
           !memcmp(mbr + 0x1b8, map->disk_signature, sizeof(map->disk_signature));
}

/* Check the label before reserving a disk. The descriptor is only 2048 bytes,
 * and each read can span several discontiguous parts of the mapped image. */
static bool has_installer_label(int fd, const struct ventoy_map *map)
{
    unsigned char data[VENTOY_ISO_SECTOR_SIZE];
    static const char label[] = "RELIEFOSINST                    ";
    uint64_t offset = FIRST_VOLUME_DESCRIPTOR * sizeof(data);
    uint32_t index = 0;
    uint64_t logical = 0;
    for (unsigned volume = 0; volume < MAX_VOLUME_DESCRIPTORS && offset < map->image_bytes;
         ++volume) {
        size_t written = 0;
        while (written < sizeof(data) && index < map->count) {
            const struct reliefos_block_extent *extent = &map->extents[index];
            uint64_t bytes = extent->count * VENTOY_DISK_SECTOR_SIZE;
            if (offset - logical >= bytes) {
                logical += bytes;
                ++index;
                continue;
            }
            uint64_t within = offset - logical;
            size_t length = sizeof(data) - written;
            if (length > bytes - within) length = bytes - within;
            if (pread_all(fd, data + written, length, extent->first * VENTOY_DISK_SECTOR_SIZE + within))
                return false;
            written += length;
            offset += length;
        }
        if (written != sizeof(data) || memcmp(data + 1, "CD001\1", 6) || data[0] == 255) break;
        if (data[0] == 1) return !memcmp(data + 40, label, sizeof(label) - 1);
    }
    return false;
}

static int find_disk(const struct ventoy_map *map, char path[sizeof("/dev/") + NAME_MAX])
{
    DIR *devices = opendir("/sys/block");
    if (!devices) return -1;
    int source = -1, error = ENODEV;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(devices);
        if (!entry) {
            if (errno) error = errno;
            break;
        }
        if (entry->d_name[0] == '.') continue;
        char candidate[sizeof("/dev/") + NAME_MAX];
        snprintf(candidate, sizeof(candidate), "/dev/%s", entry->d_name);
        int fd = open(candidate, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) continue;
        struct stat st;
        if (fstat(fd, &st) || !S_ISBLK(st.st_mode) ||
            !matches_disk(fd, map) || !has_installer_label(fd, map)) {
            close(fd);
            continue;
        }
        if (source >= 0) {
            close(fd);
            error = ENOTUNIQ;
            break;
        }
        source = fd;
        strcpy(path, candidate);
    }
    closedir(devices);
    if (source >= 0 && error != ENODEV) {
        close(source);
        source = -1;
    }
    errno = error;
    return source;
}

static bool mounted_installer(const char *target)
{
    static const char expected[] = "ReliefOS offline installer v1\n";
    char marker[sizeof(expected) - 1], extra;
    int dir = open(target, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) return false;
    int fd = openat(dir, "reliefos.id", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat packages;
    bool valid = fd >= 0 && !pread_all(fd, marker, sizeof(marker), 0) &&
        !memcmp(marker, expected, sizeof(marker)) && pread(fd, &extra, 1, sizeof(marker)) == 0 &&
        !fstatat(dir, "install/packages/packages.lst", &packages, AT_SYMLINK_NOFOLLOW) &&
        S_ISREG(packages.st_mode) && packages.st_size > 0;
    if (fd >= 0) close(fd);
    close(dir);
    return valid;
}

static int mount_map(uint64_t number, const char *target, char path[32])
{
    snprintf(path, 32, "/dev/sr%u", minor((dev_t)number));
    for (unsigned attempt = 0; attempt < 20; ++attempt) {
        struct stat st;
        if (!stat(path, &st)) {
            if (!S_ISBLK(st.st_mode) || st.st_rdev != (dev_t)number) {
                errno = ENODEV;
                return -1;
            }
            return syscall(SYS_mount, path, target, "iso9660",
                           (unsigned long)(MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC), NULL);
        }
        if (errno != ENOENT) return -1;
        nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL);
    }
    errno = ENOENT;
    return -1;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: reliefos-ventoy-media MOUNTPOINT\n");
        return 1;
    }
    struct ventoy_map *map = load_map();
    if (!map) {
        if (errno == ENOENT) return RETRY_LATER;
        perror("Ventoy: read ACPI image map");
        return 1;
    }
    char source_path[sizeof("/dev/") + NAME_MAX];
    int source = find_disk(map, source_path);
    int result = RETRY_LATER;
    if (source < 0) {
        if (errno != ENODEV && errno != ENOENT && errno != EAGAIN) {
            perror("Ventoy: identify backing disk");
            result = 1;
        }
        free(map);
        return result;
    }
    struct reliefos_block_map request = {.extents = (uintptr_t)map->extents, .count = map->count};
    char mapped_path[32];
    if (ioctl(source, RELIEFOS_BLK_MAP_CREATE, &request)) {
        if (errno != ENODEV && errno != EBUSY && errno != EAGAIN) {
            perror("Ventoy: create read-only image map");
            result = 1;
        }
    } else if (!matches_disk(source, map) || !has_installer_label(source, map)) {
        /* A write could have raced the first probe. Verify again under the guard. */
        fprintf(stderr, "Ventoy: backing disk changed while mapping the image\n");
    } else if (mount_map(request.device, argv[1], mapped_path)) {
        if (errno != ENODEV && errno != ENOENT && errno != EAGAIN) {
            perror("Ventoy: mount mapped ISO");
            result = 1;
        }
    } else if (mounted_installer(argv[1])) {
        fprintf(stderr, "Mounted ReliefOS installation medium on %s from %s (Ventoy, %s, %u extents)\n",
                argv[1], mapped_path, source_path, map->count);
        result = 0;
    } else {
        fprintf(stderr, "Ventoy: invalid ReliefOS installation medium\n");
        if (syscall(SYS_umount2, argv[1], 0UL)) perror("Ventoy: unmount invalid installation medium");
        result = 1;
    }
    /* Closing the backing descriptor releases an unsuccessful map immediately.
     * A successful mount keeps the device and the write guard until unmount. */
    close(source);
    free(map);
    return result;
}
