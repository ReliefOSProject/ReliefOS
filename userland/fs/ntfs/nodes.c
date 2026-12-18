/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "ntfs.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysmacros.h>

struct ntfs_node *ntfs_node_find(struct ntfs_volume *volume, fuse_ino_t id)
{
    for (struct ntfs_node *node = volume->nodes; node; node = node->next) {
        if (node->id == id)
            return node;
    }
    return NULL;
}

struct ntfs_node *ntfs_node_reference(struct ntfs_volume *volume, uint64_t reference)
{
    for (struct ntfs_node *node = volume->nodes; node; node = node->next) {
        if (node->reference == reference)
            return node;
    }
    return NULL;
}

struct ntfs_node *ntfs_node_get(struct ntfs_volume *volume, uint64_t reference)
{
    struct ntfs_node *node = ntfs_node_reference(volume, reference);
    if (node)
        return node;
    node = ntfs_node_reserve(volume);
    if (node)
        ntfs_node_publish(volume, node, reference);
    return node;
}

/** @copydoc ntfs_node_reserve */
struct ntfs_node *ntfs_node_reserve(struct ntfs_volume *volume)
{
    struct ntfs_node *node;
    if (volume->next_id == UINT64_MAX) {
        errno = EOVERFLOW;
        return NULL;
    }
    node = calloc(1, sizeof(*node));
    if (!node)
        return NULL;
    node->id = volume->next_id++;
    return node;
}

/** @copydoc ntfs_node_publish */
void ntfs_node_publish(struct ntfs_volume *volume, struct ntfs_node *node, uint64_t reference)
{
    node->reference = reference;
    node->next = volume->nodes;
    volume->nodes = node;
}

/** @copydoc ntfs_node_orphan */
void ntfs_node_orphan(struct ntfs_node *node, struct ntfs_node *directory)
{
    node->orphan = true;
    node->orphan_parent = directory;
    if (directory)
        directory->orphan_children++;
}

/** @copydoc ntfs_node_pinned */
bool ntfs_node_pinned(const struct ntfs_node *node)
{
    return node->id == FUSE_ROOT_ID || node->lookups || node->opens || node->orphan_children;
}

/**
 * @brief Release one marked inode's durable allocation in bounded transactions.
 * @param volume Exclusive write session.
 * @param node Sequence-qualified, unreferenced orphan.
 * @return Zero after retirement on disk, or negative errno for retry.
 */
static int reclaim_node(struct ntfs_volume *volume, const struct ntfs_node *node)
{
    int error;
    if (volume->failure)
        return volume->failure;
    do {
        error = ntfs_rs_writer_make_room(NTFS_WRITE_ARGS(volume));
        if (error)
            return error;
        /* Each step checks generation, namespace links, marker and allocation. */
        error = ntfs_rs_writer_reclaim_step(NTFS_WRITE_ARGS(volume), node->reference);
    } while (error == 0);
    return error < 0 ? error : 0;
}

/** @copydoc ntfs_node_collect */
int ntfs_node_collect(struct ntfs_volume *volume, struct ntfs_node *node)
{
    while (node && !ntfs_node_pinned(node)) {
        struct ntfs_node *parent = node->orphan_parent;
        struct ntfs_node **slot = &volume->nodes;
        int error = node->orphan ? reclaim_node(volume, node) : 0;
        if (error)
            return error;
        while (*slot != node)
            slot = &(*slot)->next;
        *slot = node->next;
        free(node);
        if (parent)
            parent->orphan_children--;
        node = parent;
    }
    return 0;
}

/**
 * @brief Convert an NTFS timestamp to a normalized POSIX timespec.
 * @param value Unsigned 100 ns units since 1601-01-01.
 * @return Signed POSIX seconds and nonnegative nanoseconds.
 */
static struct timespec unix_time(uint64_t value)
{
    struct timespec result;
    result.tv_sec = (int64_t)(value / UINT64_C(10000000)) - INT64_C(11644473600);
    result.tv_nsec = (long)(value % UINT64_C(10000000)) * 100;
    return result;
}

/** @copydoc ntfs_node_stat */
int ntfs_node_stat(struct ntfs_volume *volume, const struct ntfs_node *node, struct stat *output)
{
    struct ntfs_rs_node info;
    uint32_t owners[2];
    uint32_t legacy_mode;
    mode_t type;
    int error = ntfs_rs_stat(volume->boot, 512, volume, ntfs_device_read, volume->ea,
                             ntfs_rs_ea_scratch_size(), node->reference & NTFS_NUMBER_MASK,
                             node->reference >> 48, &info);
    if (error)
        return error;
    if (!volume->desktop) {
        error = ntfs_rs_load_security(volume->boot, 512, volume, ntfs_device_read,
                                      volume->security, ntfs_rs_security_scratch_size(), node->reference);
        if (error < 0)
            return error;
        error = relief_ntfs_security(volume->security, (size_t)error, owners, &legacy_mode);
        if (error)
            return error;
    }
    memset(output, 0, sizeof(*output));
    type = info.flags & 2 ? S_IFDIR : S_IFREG;
    if (info.reparse_tag == UINT32_C(0xa000000c) || info.reparse_tag == UINT32_C(0xa0000003) ||
        info.reparse_tag == UINT32_C(0xa000001d))
        type = S_IFLNK;
    if (info.data_size > INT64_MAX || info.allocated > INT64_MAX - 511)
        return -EOVERFLOW;
    output->st_ino = node->reference;
    if (info.mode != UINT32_MAX && (info.mode & S_IFMT))
        type = info.mode & S_IFMT;
    if (volume->desktop) {
        output->st_mode = type | (S_ISDIR(type) ? 0555 : 0444);
        output->st_uid = volume->desktop_uid;
        output->st_gid = volume->desktop_gid;
    } else {
        output->st_mode = type | (info.mode == UINT32_MAX ? legacy_mode : info.mode & 07777);
        output->st_uid = owners[0];
        output->st_gid = owners[1];
    }
    output->st_nlink = node->orphan ? 0 : info.links;
    output->st_size = (off_t)info.data_size;
    output->st_blocks = (blkcnt_t)((info.allocated + 511) / 512);
    output->st_blksize = 4096;
    output->st_rdev = makedev(info.reserved >> 20, info.reserved & 0xfffff);
    output->st_mtim = unix_time(info.times[1]);
    output->st_ctim = unix_time(info.times[2]);
    output->st_atim = unix_time(info.times[3]);
    return 0;
}

int ntfs_lookup(struct ntfs_volume *volume, uint64_t parent, const char *name, uint64_t *reference)
{
    size_t length = strlen(name);
    if (!length)
        return -ENOENT;
    if (length > 255)
        return -ENAMETOOLONG;
    if (strchr(name, '/'))
        return -EINVAL;
    return ntfs_rs_lookup_name(volume->boot, 512, volume, ntfs_device_read, volume->lookup,
                               ntfs_rs_lookup_scratch_size(), parent,
                               (const unsigned char *)name, length, reference, NULL);
}
