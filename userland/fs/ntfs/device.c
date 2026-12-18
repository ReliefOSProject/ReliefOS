/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "ntfs.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/**
 * @brief Preserve the first permanent device error for all subsequent writers.
 * @param volume Session receiving the sticky error.
 * @param error Negative errno.
 * @return Preserved negative errno.
 */
static int fail_io(struct ntfs_volume *volume, int error)
{
    if (!volume->failure)
        volume->failure = error < 0 ? error : -EIO;
    return volume->failure;
}

/**
 * @brief Validate an exact bounded device transfer without wrapping off_t.
 * @param volume Open session.
 * @param offset Starting byte offset.
 * @param length Requested bytes.
 * @return Zero or negative errno.
 */
static int check_span(const struct ntfs_volume *volume, uint64_t offset, size_t length)
{
    if (offset > volume->bytes || length > volume->bytes - offset ||
        offset > INT64_MAX || length > (uint64_t)INT64_MAX - offset)
        return -EIO;
    return 0;
}

int ntfs_device_read(void *context, uint64_t offset, unsigned char *output, size_t length)
{
    struct ntfs_volume *volume = context;
    size_t done = 0;
    int error = check_span(volume, offset, length);
    if (error)
        return error;
    while (done < length) {
        ssize_t count = pread(volume->fd, output + done, length - done, (off_t)(offset + done));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return count < 0 ? -errno : -EIO;
        done += (size_t)count;
    }
    for (size_t i = 0; i < volume->held_capacity; i++) {
        const struct ntfs_held *held = &volume->held[i];
        uint64_t start = offset > held->offset ? offset : held->offset;
        uint64_t end = offset + length;
        if (end > held->offset + held->length)
            end = held->offset + held->length;
        if (held->length && start < end)
            memcpy(output + (start - offset), held->bytes + (start - held->offset), end - start);
    }
    return 0;
}

int ntfs_device_write(void *context, uint64_t offset, const unsigned char *data, size_t length)
{
    struct ntfs_volume *volume = context;
    size_t done = 0;
    int error;
    if (volume->readonly)
        return -EROFS;
    if (volume->failure)
        return volume->failure;
    error = check_span(volume, offset, length);
    if (error)
        return fail_io(volume, error);
    while (done < length) {
        ssize_t count = pwrite(volume->fd, data + done, length - done, (off_t)(offset + done));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return fail_io(volume, count < 0 ? -errno : -EIO);
        done += (size_t)count;
    }
    return 0;
}

int ntfs_device_flush(void *context)
{
    struct ntfs_volume *volume = context;
    int result;
    if (volume->failure)
        return volume->failure;
    if (volume->readonly)
        return 0;
    do {
        result = fsync(volume->fd);
    } while (result < 0 && errno == EINTR);
    return result < 0 ? fail_io(volume, -errno) : 0;
}

/**
 * @brief Stage a metadata image in the read overlay until transaction release.
 * @param context Exclusive session pointer.
 * @param offset Device byte offset.
 * @param data Readable image copied synchronously.
 * @param length Image length, at most one 4096-byte metadata span.
 * @param first Core transaction ordering hint.
 * @return Zero or negative errno. Raw disk bytes are written by the writer callback.
 */
int ntfs_rs_hold_at(void *context, uint64_t offset, const unsigned char *data, size_t length, int first)
{
    struct ntfs_volume *volume = context;
    struct ntfs_held *slot = NULL;
    (void)first;
    if (!data || !length || length > 4096 || check_span(volume, offset, length))
        return -EINVAL;
    for (size_t i = 0; i < volume->held_capacity; i++) {
        struct ntfs_held *held = &volume->held[i];
        if (held->length == length && held->offset == offset) {
            slot = held;
            break;
        }
        if (!held->length && !slot)
            slot = held;
    }
    if (!slot)
        return -ENOSPC;
    slot->offset = offset;
    slot->length = length;
    memcpy(slot->bytes, data, length);
    return 0;
}

/**
 * @brief Remove a metadata image after commit or rollback exposes disk bytes.
 * @param context Exclusive session pointer.
 * @param offset Exact staged device byte offset.
 * @param length Exact staged image length.
 */
void ntfs_rs_release_at(void *context, uint64_t offset, size_t length)
{
    struct ntfs_volume *volume = context;
    for (size_t i = 0; i < volume->held_capacity; i++) {
        if (volume->held[i].length == length && volume->held[i].offset == offset) {
            volume->held[i].length = 0;
            return;
        }
    }
}

/**
 * @brief Write stream data through the ordered raw-device path.
 * @param context Session pointer.
 * @param offset Device byte offset.
 * @param data Readable bytes.
 * @param length Byte count.
 * @return Zero or negative errno.
 */
int ntfs_rs_write_data_at(void *context, uint64_t offset, const unsigned char *data, size_t length)
{
    return ntfs_device_write(context, offset, data, length);
}

/**
 * @brief Select the core's uncached MFT-map path.
 * @param context Session pointer.
 * @param output Optional cache destination.
 * @param capacity Destination capacity.
 * @return Zero, requesting a checked reload.
 */
size_t ntfs_rs_table_copy(void *context, unsigned char *output, size_t capacity)
{
    (void)context;
    (void)output;
    (void)capacity;
    return 0;
}

/** @brief Return the uncached map epoch. @param context Session pointer. @return Zero. */
uint64_t ntfs_rs_table_epoch(void *context)
{
    (void)context;
    return 0;
}

/** @brief Discard the empty map cache. @param context Session pointer. */
void ntfs_rs_table_drop(void *context)
{
    (void)context;
}

/**
 * @brief Accept a map-cache publication without retaining borrowed bytes.
 * @param context Session pointer.
 * @param table Checked map bytes.
 * @param length Map byte count.
 * @param start First guarded device offset.
 * @param end End of guarded device range.
 * @param epoch Publication epoch.
 */
void ntfs_rs_table_store(void *context, const unsigned char *table, size_t length,
                         uint64_t start, uint64_t end, uint64_t epoch)
{
    (void)context;
    (void)table;
    (void)length;
    (void)start;
    (void)end;
    (void)epoch;
}

/**
 * @brief Provide initialized mount-owned USN changed-range storage.
 * @param context Exclusive session pointer.
 * @param count Required number of 24-byte ranges.
 * @return Stable storage until the next call, or NULL on overflow/allocation failure.
 */
struct ntfs_changed_range *ntfs_rs_change_ranges(void *context, size_t count)
{
    struct ntfs_volume *volume = context;
    if (count > volume->range_capacity) {
        struct ntfs_changed_range *ranges;
        if (count > SIZE_MAX / sizeof(*ranges))
            return NULL;
        ranges = realloc(volume->ranges, count * sizeof(*ranges));
        if (!ranges)
            return NULL;
        memset(ranges + volume->range_capacity, 0,
               (count - volume->range_capacity) * sizeof(*ranges));
        volume->ranges = ranges;
        volume->range_capacity = count;
    }
    return volume->ranges;
}

/**
 * @brief Track USN reasons against the complete inode identity.
 * @param context Exclusive session pointer.
 * @param reference Sequence-qualified MFT reference.
 * @param update Store reasons when true, otherwise load them.
 * @param reasons Readable or writable reason bits according to update.
 * @return Whether a matching inode has an open file handle.
 */
bool ntfs_rs_change_status(void *context, uint64_t reference, bool update, uint32_t *reasons)
{
    struct ntfs_node *node = ntfs_node_reference(context, reference);
    if (!node) {
        if (!update)
            *reasons = 0;
        return false;
    }
    if (update)
        node->change_reasons = *reasons;
    else
        *reasons = node->change_reasons;
    return node->opens != 0;
}

/** @brief Read UTC in NTFS 100 ns units, saturating at the format's bounds.
 * @return Wall-clock NTFS timestamp, or zero when the clock is unavailable.
 */
uint64_t ntfs_rs_change_time(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now))
        return 0;
    __int128 ticks = ((__int128)now.tv_sec + INT64_C(11644473600)) * INT64_C(10000000) + now.tv_nsec / 100;
    if (ticks <= 0)
        return 0;
    if (ticks > UINT64_MAX)
        return UINT64_MAX;
    return (uint64_t)ticks;
}

/**
 * @brief Poison a write session and retain the engine's precise failure reason.
 * @param context Exclusive session pointer.
 * @param reason Readable, length-bounded engine reason.
 * @param length Reason byte count.
 */
void ntfs_rs_write_failure(void *context, const unsigned char *reason, size_t length)
{
    struct ntfs_volume *volume = context;
    fail_io(volume, -EIO);
    fprintf(stderr, "[reliefos-ntfs] write failure rc=%d reason=%.*s\n",
            volume->failure, (int)(length > 256 ? 256 : length), reason);
}

/**
 * @brief Record an actionable writable-mount refusal from the core admission scan.
 * @param context Session pointer.
 * @param reason Readable bounded reason.
 * @param length Reason byte count.
 */
void ntfs_rs_mount_refusal(void *context, const unsigned char *reason, size_t length)
{
    (void)context;
    fprintf(stderr, "[reliefos-ntfs] mount refusal reason=%.*s\n",
            (int)(length > 256 ? 256 : length), reason);
}

/** @brief Allocate encoded-stream scratch. @param size Byte count. @return Owned buffer or NULL. */
unsigned char *ntfs_rs_encoded_alloc(size_t size)
{
    return malloc(size);
}

/** @brief Release encoded-stream scratch. @param data Owned buffer. @param size Original byte count. */
void ntfs_rs_encoded_free(unsigned char *data, size_t size)
{
    (void)size;
    free(data);
}

/**
 * @brief Report absence of an EFS decryption identity.
 * @param context Session pointer.
 * @param hash Key fingerprint.
 * @param wrapped Wrapped key bytes.
 * @param length Wrapped key byte count.
 * @param key Output key, unused when no identity resolves.
 * @return Zero, causing the core to return its no-key error.
 */
uint32_t ntfs_rs_resolve_efs(void *context, const unsigned char *hash,
                            const unsigned char *wrapped, size_t length, unsigned char *key)
{
    (void)context;
    (void)hash;
    (void)wrapped;
    (void)length;
    (void)key;
    return 0;
}

/**
 * @brief Refuse creation of encrypted data without a configured EFS identity.
 * @param id Output key GUID.
 * @param hash Output fingerprint.
 * @param wrapped Output wrapped key.
 * @param capacity Wrapped-key output capacity.
 * @return Negative ENOKEY.
 */
int ntfs_rs_efs_wrap(unsigned char *id, unsigned char *hash, unsigned char *wrapped, size_t capacity)
{
    (void)id;
    (void)hash;
    (void)wrapped;
    (void)capacity;
    return -ENOKEY;
}

/** @brief Use the portable userspace crypto implementation. @return False. */
bool ntfs_rs_simd_begin(void)
{
    return false;
}

/** @brief Finish the portable crypto scope. */
void ntfs_rs_simd_end(void)
{
}

/** @copydoc ntfs_volume_open */
int ntfs_volume_open(struct ntfs_volume *volume, const char *path,
                     const struct ntfs_mount_options *options)
{
    struct stat attributes;
    int error;
    memset(volume, 0, sizeof(*volume));
    volume->fd = -1;
    volume->readonly = options->readonly;
    volume->desktop = options->desktop;
    volume->desktop_uid = options->uid;
    volume->desktop_gid = options->gid;
    volume->next_id = FUSE_ROOT_ID + 1;
    volume->fd = open(path, (volume->readonly ? O_RDONLY : O_RDWR) | O_EXCL | O_CLOEXEC);
    if (volume->fd < 0)
        return -errno;
    if (flock(volume->fd, LOCK_EX | LOCK_NB) || fstat(volume->fd, &attributes)) {
        error = -errno;
        goto failed;
    }
    if (S_ISBLK(attributes.st_mode)) {
        int sector_size;
        if (ioctl(volume->fd, BLKGETSIZE64, &volume->bytes) ||
            ioctl(volume->fd, BLKSSZGET, &sector_size)) {
            error = -errno;
            goto failed;
        }
        if (sector_size < 512 || sector_size > 4096 || (sector_size & (sector_size - 1))) {
            error = -EOPNOTSUPP;
            goto failed;
        }
        volume->sector_size = (unsigned int)sector_size;
    } else if (S_ISREG(attributes.st_mode) && attributes.st_size >= 512) {
        volume->bytes = (uint64_t)attributes.st_size;
    } else {
        error = -ENOTBLK;
        goto failed;
    }
    return 0;

failed:
    ntfs_volume_close(volume);
    return error;
}

/** @copydoc ntfs_volume_prepare */
int ntfs_volume_prepare(struct ntfs_volume *volume)
{
    struct ntfs_rs_node root;
    unsigned char *probe;
    int error;
    if (!volume->readonly) {
        error = relief_ntfs_recovery_prepare(volume->fd, &volume->recovery);
        if (error)
            return error;
    }
    error = ntfs_device_read(volume, 0, volume->boot, sizeof(volume->boot));
    if (error)
        return error;
    probe = malloc(ntfs_rs_probe_scratch_size());
    if (!probe)
        return -ENOMEM;
    error = ntfs_rs_probe(volume->boot, 512, volume, ntfs_device_read,
                          probe, ntfs_rs_probe_scratch_size());
    free(probe);
    if (error)
        return error;
    error = ntfs_rs_read_scratch_size(volume->boot, 512);
    if (error < 0)
        return error;
    volume->read_size = (size_t)error;
    volume->ea = malloc(ntfs_rs_ea_scratch_size());
    volume->lookup = malloc(ntfs_rs_lookup_scratch_size());
    volume->security = malloc(ntfs_rs_security_scratch_size());
    volume->read_space = malloc(volume->read_size);
    volume->mapping = malloc(ntfs_rs_sidmap_size());
    if (!volume->ea || !volume->lookup || !volume->security ||
        !volume->read_space || !volume->mapping)
        return -ENOMEM;
    if (!volume->readonly) {
        size_t metadata = relief_ntfs_metadata_size();
        size_t security = ntfs_rs_writer_security_scratch_size();
        volume->metadata = malloc(metadata > security ? metadata : security);
        volume->writer = malloc(ntfs_rs_writer_size());
        volume->arena = malloc(relief_ntfs_batch_size());
        volume->journal_map = malloc(ntfs_rs_journal_map_bytes());
        volume->held_capacity = ntfs_rs_writer_hold_capacity();
        volume->held = calloc(volume->held_capacity, sizeof(*volume->held));
        if (!volume->metadata || !volume->writer || !volume->arena ||
            !volume->journal_map || !volume->held)
            return -ENOMEM;
        error = ntfs_rs_writer_init(volume->writer, volume->boot, volume, ntfs_device_read,
                                    ntfs_device_write, ntfs_device_flush, volume->metadata,
                                    volume->arena, volume->journal_map, 1);
        if (error)
            return error;
        volume->writer_active = true;
    }
    error = ntfs_rs_stat(volume->boot, 512, volume, ntfs_device_read, volume->ea,
                         ntfs_rs_ea_scratch_size(), 5, 0, &root);
    if (error)
        return error;
    volume->nodes = calloc(1, sizeof(*volume->nodes));
    if (!volume->nodes)
        return -ENOMEM;
    volume->nodes->reference = root.file_reference;
    volume->nodes->parent_reference = root.file_reference;
    volume->nodes->id = FUSE_ROOT_ID;
    volume->nodes->lookups = 1;
    return 0;
}

/** @copydoc ntfs_volume_sync */
int ntfs_volume_sync(struct ntfs_volume *volume)
{
    int error;
    struct ntfs_node *node = volume->nodes;
    if (volume->failure)
        return volume->failure;
    if (volume->readonly)
        return 0;
    while (node) {
        bool can_collect_parent = node->orphan_parent && !ntfs_node_pinned(node);
        struct ntfs_node *next = node->next;
        error = ntfs_node_collect(volume, node);
        if (error)
            return error;
        /* A cascade can retire the saved next node as well. */
        node = can_collect_parent ? volume->nodes : next;
    }
    error = ntfs_rs_writer_drain(NTFS_WRITE_ARGS(volume), 1);
    if (error)
        return error;
    return ntfs_device_flush(volume);
}

/** @copydoc ntfs_volume_finish */
int ntfs_volume_finish(struct ntfs_volume *volume)
{
    int error = volume->unmount_error ? volume->unmount_error : volume->failure;
    while (volume->handles) {
        int closed = ntfs_handle_close(volume, volume->handles);
        if (!error)
            error = closed;
    }
    if (volume->writer_active && !error) {
        for (struct ntfs_node *node = volume->nodes; node; node = node->next)
            node->lookups = 0;
        error = ntfs_volume_sync(volume);
        if (!error)
            error = ntfs_rs_writer_finish(NTFS_WRITE_ARGS(volume));
    }
    volume->writer_active = false;
    volume->unmount_error = error;
    return error;
}

/** @copydoc ntfs_volume_close */
int ntfs_volume_close(struct ntfs_volume *volume)
{
    int error = ntfs_volume_finish(volume);
    while (volume->nodes) {
        struct ntfs_node *next = volume->nodes->next;
        free(volume->nodes);
        volume->nodes = next;
    }
    relief_ntfs_recovery_release(volume->recovery);
    if (volume->fd >= 0 && close(volume->fd) && !error)
        error = -errno;
    free(volume->writer);
    free(volume->metadata);
    free(volume->arena);
    free(volume->journal_map);
    free(volume->ea);
    free(volume->lookup);
    free(volume->security);
    free(volume->read_space);
    free(volume->mapping);
    free(volume->held);
    free(volume->ranges);
    memset(volume, 0, sizeof(*volume));
    volume->fd = -1;
    return error;
}
