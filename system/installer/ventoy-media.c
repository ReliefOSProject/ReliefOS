/* SPDX-License-Identifier: Apache-2.0 */
#define _DEFAULT_SOURCE
#include "ventoy-map.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/dm-ioctl.h>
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
            const struct ventoy_extent *extent = &map->extents[index];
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

static void dm_init(struct dm_ioctl *io, size_t size, const char *name)
{
    memset(io, 0, sizeof(*io));
    io->version[0] = 4;
    io->version[1] = 27; /* DM_DEFERRED_REMOVE */
    io->data_size = size;
    io->data_start = sizeof(*io);
    snprintf(io->name, sizeof(io->name), "%s", name);
}

static int dm_remove(int control, const char *name)
{
    struct dm_ioctl io;
    dm_init(&io, sizeof(io), name);
    io.flags = DM_DEFERRED_REMOVE;
    return ioctl(control, DM_DEV_REMOVE, &io);
}

static int dm_load(int control, const char *name, dev_t backing,
                   const struct ventoy_map *map)
{
    /* decimal major, minor and a 64-bit start sector fit within 40 bytes */
    const size_t params_size = 40;
    const size_t step = sizeof(struct dm_target_spec) + params_size;
    size_t size = sizeof(struct dm_ioctl) + map->count * step;
    struct dm_ioctl *io = calloc(1, size);
    if (!io) return -1;
    dm_init(io, size, name);
    io->flags = DM_READONLY_FLAG;
    io->target_count = map->count;
    uint64_t logical = 0;
    for (uint32_t i = 0; i < map->count; ++i) {
        struct dm_target_spec *target = (void *)((char *)(io + 1) + i * step);
        target->sector_start = logical;
        target->length = map->extents[i].count;
        target->next = step;
        memcpy(target->target_type, "linear", sizeof("linear"));
        snprintf((char *)(target + 1), params_size, "%u:%u %" PRIu64,
                 major(backing), minor(backing), map->extents[i].first);
        logical += target->length;
    }
    int result = ioctl(control, DM_TABLE_LOAD, io), error = errno;
    free(io);
    errno = error;
    return result;
}

static int open_map(dev_t number, char path[32])
{
    snprintf(path, 32, "/dev/dm-%u", minor(number));
    for (unsigned attempt = 0; attempt < 20; ++attempt) {
        int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd >= 0) {
            struct stat st;
            if (!fstat(fd, &st) && S_ISBLK(st.st_mode) && st.st_rdev == number)
                return fd;
            close(fd);
            errno = ENODEV;
            return -1;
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
        if (errno == ENODEV || errno == ENOENT || errno == EAGAIN) {
            fprintf(stderr, "Ventoy: no readable disk matches the ISO map (expected disk bytes: %" PRIu64 ")\n",
                    map->disk_bytes);
        } else {
            perror("Ventoy: identify backing disk");
            result = 1;
        }
        free(map);
        return result;
    }
    bool created = false, mounted = false;
    int control = -1, mapped = -1;
    char name[DM_NAME_LEN], mapped_path[32];
    snprintf(name, sizeof(name), "reliefos-installer-%ld", (long)getpid());
    struct stat backing;
    if (fstat(source, &backing) ||
        (control = open("/dev/mapper/control", O_RDWR | O_CLOEXEC)) < 0) {
        perror("Ventoy: open block mapper");
        goto cleanup;
    }

    struct dm_ioctl io;
    dm_init(&io, sizeof(io), name);
    if (ioctl(control, DM_DEV_CREATE, &io)) {
        perror("Ventoy: create image device");
        result = 1;
        goto cleanup;
    }
    created = true;
    if (dm_load(control, name, backing.st_rdev, map)) {
        perror("Ventoy: load image mapping");
        result = 1;
        goto cleanup;
    }
    dm_init(&io, sizeof(io), name);
    if (ioctl(control, DM_DEV_SUSPEND, &io)) {
        if (errno != ENODEV && errno != EBUSY && errno != EAGAIN) {
            perror("Ventoy: activate image mapping");
            result = 1;
        }
        goto cleanup;
    }
    if (!matches_disk(source, map) || !has_installer_label(source, map)) {
        fprintf(stderr, "Ventoy: backing disk changed while mapping the image\n");
        goto cleanup;
    }
    mapped = open_map((dev_t)io.dev, mapped_path);
    if (mapped < 0 || syscall(SYS_mount, mapped_path, argv[1], "iso9660",
                              (unsigned long)(MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC), NULL)) {
        if (errno != ENODEV && errno != ENOENT && errno != EAGAIN) {
            perror("Ventoy: mount mapped ISO");
            result = 1;
        }
        goto cleanup;
    }
    mounted = true;
    if (!mounted_installer(argv[1])) {
        fprintf(stderr, "Ventoy: invalid ReliefOS installation medium\n");
        result = 1;
        goto cleanup;
    }
    if (dm_remove(control, name)) {
        perror("Ventoy: schedule image device removal");
        result = 1;
        goto cleanup;
    }
    created = false;
    fprintf(stderr, "Mounted ReliefOS installation medium on %s from %s (Ventoy, %s, %u extents)\n",
            argv[1], mapped_path, source_path, map->count);
    result = 0;
cleanup:
    if (mounted && result && syscall(SYS_umount2, argv[1], 0UL))
        perror("Ventoy: unmount invalid installation medium");
    if (mapped >= 0) close(mapped);
    if (created && dm_remove(control, name)) perror("Ventoy: remove image device");
    if (control >= 0) close(control);
    close(source);
    free(map);
    return result;
}
