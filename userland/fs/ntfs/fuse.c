/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "ntfs.h"
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysmacros.h>
#include <sys/xattr.h>
#include <unistd.h>

#define ACL_ACCESS "system.posix_acl_access"
#define ACL_DEFAULT "system.posix_acl_default"
#define FILE_CAPABILITY "security.capability"
#define NTFS_ATTRIBUTES "system.ntfs_attrib"
#define NTFS_ATTRIBUTES_BE "system.ntfs_attrib_be"
#define NTFS_SET_ATTRIBUTES UINT32_C(0x3127)
#define NTFS_COMPRESSED UINT32_C(0x0800)
#define NTFS_IO_SIZE (256U * 1024U)

/**
 * @brief Complete a synchronous FUSE request with a normalized status.
 * @param req Request consumed by the reply.
 * @param error Zero or negative errno.
 */
static void reply_status(fuse_req_t req, int error)
{
    fuse_reply_err(req, error < 0 ? -error : error);
}

/**
 * @brief Resolve a request node and reply ESTALE when its identity expired.
 * @param req Current request, consumed on failure.
 * @param id Mount-local node ID.
 * @return Borrowed live node or NULL after replying.
 */
static struct ntfs_node *request_node(fuse_req_t req, fuse_ino_t id)
{
    struct ntfs_node *node = ntfs_node_find(fuse_req_userdata(req), id);
    if (!node)
        reply_status(req, -ESTALE);
    return node;
}

/**
 * @brief Validate a live per-open handle without dereferencing wire pointers.
 * @param volume Exclusive session.
 * @param id Expected node ID.
 * @param fi FUSE open information containing an opaque monotonically issued ID.
 * @return Borrowed matching handle or NULL.
 */
static struct ntfs_handle *find_handle(struct ntfs_volume *volume, fuse_ino_t id,
                                      const struct fuse_file_info *fi)
{
    if (!fi)
        return NULL;
    for (struct ntfs_handle *handle = volume->handles; handle; handle = handle->next) {
        if (handle->id == fi->fh && handle->node->id == id)
            return handle;
    }
    return NULL;
}

/**
 * @brief Reserve handle memory before an open can create or truncate a file.
 * @param volume Exclusive session issuing the next unique open ID.
 * @param node Existing target, or NULL before creation.
 * @return Unpublished handle or NULL with errno set.
 */
static struct ntfs_handle *reserve_handle(struct ntfs_volume *volume, const struct ntfs_node *node)
{
    struct ntfs_handle *handle;
    if (volume->next_handle == UINT64_MAX || (node && node->opens == UINT64_MAX)) {
        errno = EOVERFLOW;
        return NULL;
    }
    handle = calloc(1, sizeof(*handle));
    if (!handle)
        return NULL;
    handle->id = ++volume->next_handle;
    return handle;
}

/**
 * @brief Transfer a reserved handle to the session and add its open reference.
 * @param volume Exclusive session receiving ownership.
 * @param handle Reserved handle.
 * @param node Live target.
 * @param fi Open flags, receiving the handle ID and cache policy.
 * @param directory Select a directory stream.
 */
static void publish_handle(struct ntfs_volume *volume, struct ntfs_handle *handle,
                           struct ntfs_node *node, struct fuse_file_info *fi, bool directory)
{
    handle->node = node;
    handle->flags = fi->flags;
    handle->directory = directory;
    handle->next = volume->handles;
    volume->handles = handle;
    node->opens++;
    fi->fh = handle->id;
    fi->keep_cache = 0;
}

/**
 * @brief Drop one open reference and reclaim an eligible durable orphan.
 * @param volume Exclusive session.
 * @param handle Live handle, consumed even on error.
 * @return Zero or a delayed close/writeback/reclamation error.
 */
int ntfs_handle_close(struct ntfs_volume *volume, struct ntfs_handle *handle)
{
    struct ntfs_node *node = handle->node;
    struct ntfs_handle **slot = &volume->handles;
    int error = volume->failure, collected;
    if (!volume->readonly && node->opens == 1 && !error) {
        error = ntfs_mutation(volume);
        if (!error)
            error = ntfs_rs_writer_trim(NTFS_WRITE_ARGS(volume), node->reference, true);
    }
    while (*slot && *slot != handle)
        slot = &(*slot)->next;
    if (*slot)
        *slot = handle->next;
    node->opens--;
    free(handle->cookies);
    free(handle);
    collected = ntfs_node_collect(volume, node);
    return error ? error : collected;
}

/**
 * @brief Prepare a sequence-qualified zero-timeout FUSE entry.
 * @param volume Exclusive session.
 * @param node Live target.
 * @param entry Writable reply structure.
 * @return Zero or negative errno.
 */
static int make_entry(struct ntfs_volume *volume, struct ntfs_node *node, struct fuse_entry_param *entry)
{
    memset(entry, 0, sizeof(*entry));
    entry->ino = node->id;
    entry->generation = node->reference >> 48;
    return ntfs_node_stat(volume, node, &entry->attr);
}

/**
 * @brief Publish one lookup reference, rolling it back if the reply is rejected.
 * @param req Current lookup-like request.
 * @param node Live target.
 */
static void reply_entry(fuse_req_t req, struct ntfs_node *node)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct fuse_entry_param entry;
    int error = make_entry(volume, node, &entry);
    if (!error && node->lookups == UINT64_MAX)
        error = -EOVERFLOW;
    if (error) {
        reply_status(req, error);
        ntfs_node_collect(volume, node);
        return;
    }
    node->lookups++;
    if (fuse_reply_entry(req, &entry) < 0) {
        node->lookups--;
        ntfs_node_collect(volume, node);
    }
}

/**
 * @brief Check directory type and requested search or mutation permissions.
 * @param req Current request.
 * @param node Live directory candidate.
 * @param mask Required R_OK, W_OK and X_OK bits.
 * @return Zero or negative errno.
 */
static int directory_access(fuse_req_t req, struct ntfs_node *node, int mask)
{
    struct stat attributes;
    int error = ntfs_node_stat(fuse_req_userdata(req), node, &attributes);
    if (error)
        return error;
    if ((mask & W_OK) && node->orphan)
        return -ENOENT;
    return S_ISDIR(attributes.st_mode) ? ntfs_access(req, node, mask) : -ENOTDIR;
}

/**
 * @brief Attempt collection after a namespace request, retaining any failed orphan.
 * @param volume Exclusive session.
 * @param node Candidate, possibly freed by the call.
 */
static void collect_node(struct ntfs_volume *volume, struct ntfs_node *node)
{
    if (node) {
        int error = ntfs_node_collect(volume, node);
        if (error)
            fprintf(stderr, "[reliefos-ntfs] orphan reclaim rc=%d\n", error);
    }
}

/**
 * @brief Resolve and register a named child without publishing a lookup count.
 * @param volume Exclusive session.
 * @param parent Live parent.
 * @param name Linux byte name.
 * @param child Receives a borrowed child node.
 * @return Zero or negative errno.
 */
static int named_node(struct ntfs_volume *volume, struct ntfs_node *parent,
                       const char *name, struct ntfs_node **child)
{
    uint64_t reference;
    int error = ntfs_lookup(volume, parent->reference, name, &reference);
    *child = NULL;
    if (error)
        return error;
    *child = ntfs_node_get(volume, reference);
    if (!*child)
        return -errno;
    (*child)->parent_reference = parent->reference;
    return 0;
}

/**
 * @brief Check Linux sticky-directory deletion rules and inode flags.
 * @param req Current namespace request.
 * @param parent Live parent directory.
 * @param victim Live entry being removed or replaced.
 * @return Zero or negative errno.
 */
static int may_remove(fuse_req_t req, struct ntfs_node *parent, struct ntfs_node *victim)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct stat directory, attributes;
    uid_t uid = fuse_req_ctx(req)->uid;
    int error = directory_access(req, parent, W_OK | X_OK);
    if (!error)
        error = ntfs_mutable(volume, parent, false);
    if (!error)
        error = ntfs_mutable(volume, victim, false);
    if (!error)
        error = ntfs_node_stat(volume, parent, &directory);
    if (!error)
        error = ntfs_node_stat(volume, victim, &attributes);
    if (!error && (directory.st_mode & S_ISVTX) && uid != directory.st_uid && uid != attributes.st_uid &&
        !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_FOWNER)))
        error = -EPERM;
    return error;
}

/**
 * @brief Update access time separately from a successful data read.
 * @param volume Exclusive write session.
 * @param node Live target.
 * @param now New NTFS access timestamp.
 */
static void touch_atime(struct ntfs_volume *volume, struct ntfs_node *node, uint64_t now)
{
    uint64_t times[4] = {0, 0, 0, now};
    int error = ntfs_mutation(volume);
    if (!error)
        error = ntfs_rs_writer_set_times(NTFS_WRITE_ARGS(volume), node->reference, times, 8, 0, 0);
    if (error)
        fprintf(stderr, "[reliefos-ntfs] access time update rc=%d\n", error);
}

/**
 * @brief Clear privileges before changing file contents or ownership.
 * @param req Current authorized mutation request.
 * @param node Live target.
 * @param attributes Current target metadata.
 * @param ownership Force clearing set-ID bits for chown.
 * @return Zero or negative errno.
 */
static int drop_privileges(fuse_req_t req, struct ntfs_node *node, const struct stat *attributes, bool ownership)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    mode_t mode = attributes->st_mode;
    int error = 0;
    if (S_ISDIR(mode))
        return 0;
    if (ownership || ((mode & (S_ISUID | S_ISGID)) &&
                      !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_FSETID)))) {
        mode &= ~S_ISUID;
        if (mode & S_IXGRP)
            mode &= ~S_ISGID;
    }
    if (mode != attributes->st_mode)
        error = ntfs_chmod(volume, node, mode);
    if (error)
        return error;
    error = ntfs_rs_get_ea(volume->boot, volume, ntfs_device_read, volume->ea, node->reference,
                          (const unsigned char *)FILE_CAPABILITY, sizeof(FILE_CAPABILITY) - 1, NULL, 0);
    if (error < 0)
        return error == -ENODATA ? 0 : error;
    return ntfs_rs_writer_set_ea(NTFS_WRITE_ARGS(volume), node->reference,
                                 (const unsigned char *)FILE_CAPABILITY, sizeof(FILE_CAPABILITY) - 1,
                                 NULL, 0, 1, 0, UINT32_MAX);
}

/**
 * @brief Negotiate serialized FUSE requests within libfuse and writer limits.
 * @param context Exclusive volume.
 * @param connection Kernel/libfuse capabilities and requested limits.
 */
static void fs_init(void *context, struct fuse_conn_info *connection)
{
    (void)context;
    connection->want &= ~(FUSE_CAP_ASYNC_READ | FUSE_CAP_POSIX_LOCKS | FUSE_CAP_FLOCK_LOCKS |
                          FUSE_CAP_WRITEBACK_CACHE | FUSE_CAP_SPLICE_READ | FUSE_CAP_SPLICE_WRITE |
                          FUSE_CAP_SPLICE_MOVE);
    connection->want |= connection->capable & (FUSE_CAP_ATOMIC_O_TRUNC | FUSE_CAP_DONT_MASK);
    if (connection->max_write > relief_ntfs_max_write())
        connection->max_write = (unsigned int)relief_ntfs_max_write();
    connection->max_readahead = NTFS_IO_SIZE;
}

/**
 * @brief Complete the final journal checkpoint before the kernel drops its block claim.
 * @param context Exclusive volume after the last client request.
 */
static void fs_destroy(void *context)
{
    ntfs_volume_finish(context);
}

/**
 * @brief Resolve a child and retain its inode through LOOKUP-to-OPEN races.
 * @param req Lookup request.
 * @param parent Parent node ID.
 * @param name Requested Linux byte name.
 */
static void fs_lookup(fuse_req_t req, fuse_ino_t parent, const char *name)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *directory = request_node(req, parent), *node = NULL;
    int error;
    uint64_t reference;
    if (!directory)
        return;
    error = directory_access(req, directory, X_OK);
    if (!error && !strcmp(name, "."))
        node = directory;
    else if (!error && !strcmp(name, "..")) {
        reference = directory->parent_reference;
        if (parent == FUSE_ROOT_ID)
            reference = directory->reference;
        if (!reference)
            error = ntfs_rs_parent(volume->boot, volume, ntfs_device_read, volume->ea,
                                    directory->reference, &reference);
        if (!error) {
            node = ntfs_node_get(volume, reference);
            if (!node)
                error = -errno;
        }
    } else if (!error)
        error = named_node(volume, directory, name, &node);
    if (error)
        reply_status(req, error);
    else
        reply_entry(req, node);
}

/**
 * @brief Drop kernel lookup references and reclaim only after all users drain.
 * @param req Forget request, completed without a wire reply.
 * @param ino Target node ID.
 * @param count Number of kernel lookups to release.
 */
static void fs_forget(fuse_req_t req, fuse_ino_t ino, unsigned long count)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = ntfs_node_find(volume, ino);
    if (node) {
        node->lookups = count > node->lookups ? 0 : node->lookups - count;
        collect_node(volume, node);
    }
    fuse_reply_none(req);
}

/**
 * @brief Report sequence-checked inode attributes.
 * @param req Attribute request.
 * @param ino Target node ID.
 * @param fi Optional descriptor information.
 */
static void fs_getattr(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = request_node(req, ino);
    struct stat attributes;
    int error;
    if (!node)
        return;
    if (fi && !find_handle(volume, ino, fi)) {
        reply_status(req, -EBADF);
        return;
    }
    error = ntfs_node_stat(volume, node, &attributes);
    if (error)
        reply_status(req, error);
    else
        fuse_reply_attr(req, &attributes, 0);
}

/**
 * @brief Check access(2) with current supplementary groups and POSIX ACLs.
 * @param req Access request.
 * @param ino Target node ID.
 * @param mask Requested R_OK, W_OK and X_OK bits.
 */
static void fs_access(fuse_req_t req, fuse_ino_t ino, int mask)
{
    struct ntfs_node *node = request_node(req, ino);
    if (node)
        reply_status(req, ntfs_access(req, node, mask));
}

/**
 * @brief Convert a representable POSIX timestamp to unsigned NTFS units.
 * @param value Valid normalized POSIX time.
 * @param output Receives 100 ns units since 1601.
 * @return Zero or negative EOVERFLOW/EINVAL.
 */
static int encode_time(struct timespec value, uint64_t *output)
{
    uint64_t seconds, fraction;
    if (value.tv_nsec < 0 || value.tv_nsec >= 1000000000L)
        return -EINVAL;
    if (value.tv_sec < -INT64_C(11644473600) ||
        value.tv_sec > (int64_t)(UINT64_MAX / UINT64_C(10000000)) - INT64_C(11644473600))
        return -EOVERFLOW;
    seconds = (uint64_t)(value.tv_sec + INT64_C(11644473600));
    fraction = (uint64_t)value.tv_nsec / 100;
    if (seconds > (UINT64_MAX - fraction) / UINT64_C(10000000))
        return -EOVERFLOW;
    *output = seconds * UINT64_C(10000000) + fraction;
    return 0;
}

/**
 * @brief Apply authorized chmod, chown, truncate and utimens requests.
 * @param req Attribute mutation request.
 * @param ino Target node ID.
 * @param attributes Requested values selected by to_set.
 * @param to_set FUSE_SET_ATTR flags.
 * @param fi Optional open descriptor for ftruncate.
 */
static void fs_setattr(fuse_req_t req, fuse_ino_t ino, struct stat *attributes,
                        int to_set, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    const struct fuse_ctx *caller = fuse_req_ctx(req);
    struct ntfs_node *node = request_node(req, ino);
    struct ntfs_handle *handle = find_handle(volume, ino, fi);
    struct stat current;
    uint64_t times[4] = {0};
    uint64_t capabilities = 0;
    uint32_t valid = 4;
    mode_t mode = attributes->st_mode & 07777;
    bool owner;
    int error, membership;
    if (!node)
        return;
    error = ntfs_node_stat(volume, node, &current);
    if (error)
        goto done;
    if (to_set & (FUSE_SET_ATTR_MODE | FUSE_SET_ATTR_UID | FUSE_SET_ATTR_GID | FUSE_SET_ATTR_ATIME |
                   FUSE_SET_ATTR_MTIME | FUSE_SET_ATTR_ATIME_NOW | FUSE_SET_ATTR_MTIME_NOW))
        capabilities = ntfs_request_capabilities(req);
    owner = caller->uid == current.st_uid;
    if (fi && !handle) {
        error = -EBADF;
        goto done;
    }
    if ((to_set & FUSE_SET_ATTR_MODE) && !owner && !(capabilities & NTFS_CAP_MASK(CAP_FOWNER))) {
        error = -EPERM;
        goto done;
    }
    if ((to_set & (FUSE_SET_ATTR_UID | FUSE_SET_ATTR_GID)) && !owner &&
        !(capabilities & NTFS_CAP_MASK(CAP_CHOWN))) {
        error = -EPERM;
        goto done;
    }
    if ((to_set & FUSE_SET_ATTR_UID) && (attributes->st_uid == (uid_t)-1 ||
        (attributes->st_uid != current.st_uid && !(capabilities & NTFS_CAP_MASK(CAP_CHOWN))))) {
        error = -EPERM;
        goto done;
    }
    if ((to_set & FUSE_SET_ATTR_GID) && attributes->st_gid == (gid_t)-1) {
        error = -EINVAL;
        goto done;
    }
    if ((to_set & FUSE_SET_ATTR_GID) && attributes->st_gid != current.st_gid &&
        !(capabilities & NTFS_CAP_MASK(CAP_CHOWN))) {
        membership = ntfs_group_member(req, attributes->st_gid);
        if (membership <= 0) {
            error = membership < 0 ? membership : -EPERM;
            goto done;
        }
    }
    if ((to_set & FUSE_SET_ATTR_MODE) && (mode & S_ISGID) && !(capabilities & NTFS_CAP_MASK(CAP_FSETID))) {
        membership = ntfs_group_member(req, (to_set & FUSE_SET_ATTR_GID) ? attributes->st_gid : current.st_gid);
        if (membership < 0) {
            error = membership;
            goto done;
        }
        if (!membership)
            mode &= ~S_ISGID;
    }
    if (to_set & FUSE_SET_ATTR_SIZE) {
        if (!S_ISREG(current.st_mode) || attributes->st_size < 0) {
            error = S_ISDIR(current.st_mode) ? -EISDIR : -EINVAL;
            goto done;
        }
        if (handle && (handle->flags & O_ACCMODE) == O_RDONLY) {
            error = -EBADF;
            goto done;
        }
        if (!handle) {
            error = ntfs_access(req, node, W_OK);
            if (error)
                goto done;
        }
    }
    if ((to_set & (FUSE_SET_ATTR_ATIME | FUSE_SET_ATTR_MTIME |
                   FUSE_SET_ATTR_ATIME_NOW | FUSE_SET_ATTR_MTIME_NOW)) &&
        !owner && !(capabilities & NTFS_CAP_MASK(CAP_FOWNER))) {
        bool explicit_time = ((to_set & FUSE_SET_ATTR_ATIME) && !(to_set & FUSE_SET_ATTR_ATIME_NOW)) ||
                             ((to_set & FUSE_SET_ATTR_MTIME) && !(to_set & FUSE_SET_ATTR_MTIME_NOW));
        error = explicit_time ? -EPERM : ntfs_access(req, node, W_OK);
        if (error)
            goto done;
    }
    times[2] = ntfs_rs_change_time();
    if (to_set & (FUSE_SET_ATTR_ATIME | FUSE_SET_ATTR_ATIME_NOW)) {
        valid |= 8;
        error = encode_time(attributes->st_atim, &times[3]);
        if (to_set & FUSE_SET_ATTR_ATIME_NOW) {
            times[3] = times[2];
            error = 0;
        }
        if (error)
            goto done;
    }
    if (to_set & (FUSE_SET_ATTR_MTIME | FUSE_SET_ATTR_MTIME_NOW)) {
        valid |= 2;
        error = encode_time(attributes->st_mtim, &times[1]);
        if (to_set & FUSE_SET_ATTR_MTIME_NOW) {
            times[1] = times[2];
            error = 0;
        }
        if (error)
            goto done;
    }
    error = ntfs_mutable(volume, node, false);
    if (!error)
        error = ntfs_mutation(volume);
    if (!error && (to_set & (FUSE_SET_ATTR_SIZE | FUSE_SET_ATTR_UID | FUSE_SET_ATTR_GID)))
        error = drop_privileges(req, node, &current, (to_set & (FUSE_SET_ATTR_UID | FUSE_SET_ATTR_GID)) != 0);
    if (!error && (to_set & (FUSE_SET_ATTR_UID | FUSE_SET_ATTR_GID))) {
        gid_t root_group = 0;
        uint32_t uid = (to_set & FUSE_SET_ATTR_UID) ? attributes->st_uid : current.st_uid;
        uint32_t gid = (to_set & FUSE_SET_ATTR_GID) ? attributes->st_gid : current.st_gid;
        error = relief_ntfs_mapping(volume->mapping, uid, gid);
        if (!error)
            error = ntfs_rs_writer_chown(NTFS_WRITE_ARGS(volume), node->reference,
                                         (to_set & FUSE_SET_ATTR_UID) ? uid : UINT32_MAX,
                                         (to_set & FUSE_SET_ATTR_GID) ? gid : UINT32_MAX,
                                         volume->mapping, 0, &root_group, 1);
    }
    if (!error && (to_set & FUSE_SET_ATTR_MODE))
        error = ntfs_chmod(volume, node, mode);
    if (!error && (to_set & FUSE_SET_ATTR_SIZE))
        error = ntfs_rs_writer_resize(NTFS_WRITE_ARGS(volume), node->reference, (uint64_t)attributes->st_size);
    if (!error && valid != 4)
        error = ntfs_rs_writer_set_times(NTFS_WRITE_ARGS(volume), node->reference, times, valid, 0, 0);
    if (!error)
        error = ntfs_node_stat(volume, node, &current);
done:
    if (error)
        reply_status(req, error);
    else
        fuse_reply_attr(req, &current, 0);
}

/**
 * @brief Create a file, directory, symlink or special inode with inherited ACLs.
 * @param req Current creation request.
 * @param parent Live parent directory.
 * @param name New Linux byte name.
 * @param mode Requested inode type and permissions.
 * @param target Symlink bytes or little-endian major/minor bytes for special files.
 * @param target_length Target byte count.
 * @param kind Core file 0, directory 1, symlink 2 or special 3.
 * @param result Receives a borrowed node on success.
 * @return Zero or negative errno.
 */
static int create_node(fuse_req_t req, struct ntfs_node *parent, const char *name, mode_t mode,
                        const unsigned char *target, size_t target_length, int kind, struct ntfs_node **result)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    const struct fuse_ctx *caller = fuse_req_ctx(req);
    struct stat attributes;
    struct ntfs_node *reserved = NULL;
    unsigned char *packed = NULL;
    size_t packed_length = 0, name_length = strlen(name);
    uint64_t reference;
    uid_t uid = caller->uid;
    gid_t gid = caller->gid;
    int error, descriptor_length;
    *result = NULL;
    if (!name_length || !strcmp(name, ".") || !strcmp(name, "..") || strchr(name, '/'))
        return -EINVAL;
    if (name_length > 255)
        return -ENAMETOOLONG;
    error = directory_access(req, parent, W_OK | X_OK);
    if (!error)
        error = ntfs_mutable(volume, parent, true);
    if (!error)
        error = ntfs_node_stat(volume, parent, &attributes);
    if (error)
        return error;
    if (attributes.st_mode & S_ISGID) {
        gid = attributes.st_gid;
        if (S_ISDIR(mode))
            mode |= S_ISGID;
    }
    if (!S_ISDIR(mode) && (mode & S_ISGID) && !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_FSETID))) {
        error = ntfs_group_member(req, gid);
        if (error < 0)
            return error;
        if (!error)
            mode &= ~S_ISGID;
    }
    error = ntfs_acl_inherit(req, parent, &mode, &packed, &packed_length);
    if (!error)
        error = relief_ntfs_mapping(volume->mapping, uid, gid);
    if (!error)
        error = ntfs_mutation(volume);
    if (!error)
        error = ntfs_rs_writer_reserve(NTFS_WRITE_ARGS(volume));
    if (error)
        goto done;
    descriptor_length = ntfs_rs_load_security(volume->boot, 512, volume, ntfs_device_read,
                                              volume->security, ntfs_rs_security_scratch_size(), parent->reference);
    if (descriptor_length < 0) {
        error = descriptor_length;
        goto done;
    }
    reserved = ntfs_node_reserve(volume);
    if (!reserved) {
        error = -errno;
        goto done;
    }
    error = ntfs_rs_writer_create(NTFS_WRITE_ARGS(volume), parent->reference,
                                  (const unsigned char *)name, name_length, volume->security,
                                  (size_t)descriptor_length, volume->mapping, uid, gid, mode,
                                  ntfs_rs_change_time(), kind, target, target_length,
                                  packed, packed_length, &reference, 1);
    if (!error) {
        ntfs_node_publish(volume, reserved, reference);
        reserved->parent_reference = parent->reference;
        *result = reserved;
        reserved = NULL;
    }
done:
    free(reserved);
    free(packed);
    return error;
}

/**
 * @brief Create and open a regular inode, publishing lookup and open references.
 * @param req Create request.
 * @param parent Parent node ID.
 * @param name New name.
 * @param mode Requested permissions.
 * @param fi Open flags and writable reply information.
 */
static void fs_create(fuse_req_t req, fuse_ino_t parent, const char *name, mode_t mode, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *directory = request_node(req, parent), *node = NULL;
    struct ntfs_handle *handle;
    struct fuse_entry_param entry;
    int error;
    if (!directory)
        return;
    handle = reserve_handle(volume, NULL);
    if (!handle) {
        reply_status(req, -errno);
        return;
    }
    error = create_node(req, directory, name, S_IFREG | (mode & 07777), NULL, 0, 0, &node);
    if (!error)
        error = make_entry(volume, node, &entry);
    if (error) {
        reply_status(req, error);
        free(handle);
        collect_node(volume, node);
        return;
    }
    publish_handle(volume, handle, node, fi, false);
    node->lookups++;
    if (fuse_reply_create(req, &entry, fi) < 0) {
        node->lookups--;
        ntfs_handle_close(volume, handle);
    }
}

/**
 * @brief Create a directory and publish its lookup reference.
 * @param req Mkdir request.
 * @param parent Parent node ID.
 * @param name New name.
 * @param mode Requested permissions.
 */
static void fs_mkdir(fuse_req_t req, fuse_ino_t parent, const char *name, mode_t mode)
{
    struct ntfs_node *directory = request_node(req, parent), *node = NULL;
    int error;
    if (!directory)
        return;
    error = create_node(req, directory, name, S_IFDIR | (mode & 07777), NULL, 0, 1, &node);
    if (error)
        reply_status(req, error);
    else
        reply_entry(req, node);
}

/**
 * @brief Create a Linux symbolic link as a native NTFS reparse point.
 * @param req Symlink request.
 * @param target NUL-terminated link target.
 * @param parent Parent node ID.
 * @param name New name.
 */
static void fs_symlink(fuse_req_t req, const char *target, fuse_ino_t parent, const char *name)
{
    struct ntfs_node *directory = request_node(req, parent), *node = NULL;
    int error;
    if (!directory)
        return;
    error = create_node(req, directory, name, S_IFLNK | 0777,
                         (const unsigned char *)target, strlen(target), 2, &node);
    if (error)
        reply_status(req, error);
    else
        reply_entry(req, node);
}

/**
 * @brief Create regular, FIFO, socket or root-authorized device nodes.
 * @param req Mknod request.
 * @param parent Parent node ID.
 * @param name New name.
 * @param mode Requested type and permissions.
 * @param device Device number for character or block nodes.
 */
static void fs_mknod(fuse_req_t req, fuse_ino_t parent, const char *name, mode_t mode, dev_t device)
{
    struct ntfs_node *directory = request_node(req, parent), *node = NULL;
    uint32_t target[2] = {htole32(major(device)), htole32(minor(device))};
    int error;
    if (!directory)
        return;
    if (!(mode & S_IFMT))
        mode |= S_IFREG;
    if (!S_ISREG(mode) && !S_ISFIFO(mode) && !S_ISSOCK(mode) && !S_ISCHR(mode) && !S_ISBLK(mode)) {
        reply_status(req, -EINVAL);
        return;
    }
    if ((S_ISCHR(mode) || S_ISBLK(mode)) && !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_MKNOD))) {
        reply_status(req, -EPERM);
        return;
    }
    error = create_node(req, directory, name, mode, (const unsigned char *)target,
                         S_ISREG(mode) ? 0 : sizeof(target), S_ISREG(mode) ? 0 : 3, &node);
    if (error)
        reply_status(req, error);
    else
        reply_entry(req, node);
}

/**
 * @brief Read a checked link target while preserving Linux byte names.
 * @param req Readlink request.
 * @param ino Link node ID.
 */
static void fs_readlink(fuse_req_t req, fuse_ino_t ino)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = request_node(req, ino);
    char target[PATH_MAX + 1];
    int result;
    if (!node)
        return;
    result = ntfs_rs_read_link(volume->boot, volume, ntfs_device_read, volume->ea,
                               node->reference, node->parent_reference,
                               (unsigned char *)target, PATH_MAX);
    if (result < 0)
        reply_status(req, result);
    else {
        target[result] = 0;
        fuse_reply_readlink(req, target);
    }
}

/**
 * @brief Open a checked file or directory using independent descriptor state.
 * @param req Open request.
 * @param ino Node ID.
 * @param fi Request flags and writable handle reply.
 * @param directory Select a directory stream.
 */
static void open_node(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi, bool directory)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = request_node(req, ino);
    struct ntfs_handle *handle = NULL;
    struct stat attributes;
    int mask, error;
    if (!node)
        return;
    error = ntfs_node_stat(volume, node, &attributes);
    if (!error && directory != !!S_ISDIR(attributes.st_mode))
        error = directory ? -ENOTDIR : -EISDIR;
    if (!error && !directory && !S_ISREG(attributes.st_mode))
        error = S_ISLNK(attributes.st_mode) ? -ELOOP : -ENXIO;
    if (!error && (fi->flags & O_NOATIME) && fuse_req_ctx(req)->uid != attributes.st_uid &&
        !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_FOWNER)))
        error = -EPERM;
    mask = directory ? R_OK : (fi->flags & O_ACCMODE) == O_RDONLY ? R_OK :
           (fi->flags & O_ACCMODE) == O_WRONLY ? W_OK : R_OK | W_OK;
    if (fi->flags & O_TRUNC)
        mask |= W_OK;
    if (!error)
        error = ntfs_access(req, node, mask);
    if (!error && (mask & W_OK))
        error = ntfs_mutable(volume, node, !!(fi->flags & O_APPEND));
    if (!error) {
        handle = reserve_handle(volume, node);
        if (!handle)
            error = -errno;
    }
    if (!error && (fi->flags & O_TRUNC)) {
        error = ntfs_mutable(volume, node, false);
        if (!error)
            error = ntfs_mutation(volume);
        if (!error)
            error = drop_privileges(req, node, &attributes, false);
        if (!error)
            error = ntfs_rs_writer_resize(NTFS_WRITE_ARGS(volume), node->reference, 0);
    }
    if (error) {
        free(handle);
        reply_status(req, error);
        return;
    }
    publish_handle(volume, handle, node, fi, directory);
    if (fuse_reply_open(req, fi) < 0)
        ntfs_handle_close(volume, handle);
}

/** @brief Open a regular file. @param req Request. @param ino Node ID. @param fi Open flags/result. */
static void fs_open(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi)
{
    open_node(req, ino, fi, false);
}

/** @brief Open a directory. @param req Request. @param ino Node ID. @param fi Open flags/result. */
static void fs_opendir(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi)
{
    open_node(req, ino, fi, true);
}

/**
 * @brief Read a bounded initialized stream range through an authorized handle.
 * @param req Read request.
 * @param ino Node ID.
 * @param size Maximum requested bytes.
 * @param offset Nonnegative stream position.
 * @param fi Previously opened descriptor.
 */
static void fs_read(fuse_req_t req, fuse_ino_t ino, size_t size, off_t offset, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_handle *handle = find_handle(volume, ino, fi);
    struct stat attributes;
    unsigned char *buffer = NULL;
    int error;
    if (!handle || handle->directory || (handle->flags & O_ACCMODE) == O_WRONLY) {
        reply_status(req, -EBADF);
        return;
    }
    error = offset < 0 ? -EINVAL : ntfs_node_stat(volume, handle->node, &attributes);
    if (error)
        goto done;
    if (offset >= attributes.st_size)
        size = 0;
    else if (size > (uint64_t)(attributes.st_size - offset))
        size = (size_t)(attributes.st_size - offset);
    if (size) {
        buffer = malloc(size);
        if (!buffer) {
            error = -ENOMEM;
            goto done;
        }
        for (size_t done = 0; done < size && !error;) {
            size_t count = size - done;
            if (count > NTFS_IO_SIZE)
                count = NTFS_IO_SIZE;
            error = ntfs_rs_read_file(volume->boot, 512, volume, ntfs_device_read,
                                     volume->read_space, volume->read_size, handle->node->reference,
                                     (uint64_t)offset + done, buffer + done, count);
            done += count;
        }
    }
    if (!error && !volume->readonly && !(handle->flags & O_NOATIME)) {
        uint64_t now = ntfs_rs_change_time();
        uint64_t atime;
        if (!encode_time(attributes.st_atim, &atime) &&
            (attributes.st_atim.tv_sec <= attributes.st_mtim.tv_sec ||
             attributes.st_atim.tv_sec <= attributes.st_ctim.tv_sec ||
             (now > atime && now - atime > UINT64_C(864000000000))))
            touch_atime(volume, handle->node, now);
    }
done:
    if (error)
        reply_status(req, error);
    else
        fuse_reply_buf(req, (const char *)buffer, size);
    free(buffer);
}

/**
 * @brief Serialize positional writes, privilege removal and O_APPEND allocation.
 * @param req Write request.
 * @param ino Node ID.
 * @param buffer Readable request bytes.
 * @param size Byte count.
 * @param offset Stream position, replaced by EOF for non-writeback O_APPEND.
 * @param fi Previously opened writable descriptor.
 */
static void fs_write(fuse_req_t req, fuse_ino_t ino, const char *buffer, size_t size,
                      off_t offset, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_handle *handle = find_handle(volume, ino, fi);
    struct stat attributes;
    bool append;
    int error;
    if (!handle || handle->directory || (handle->flags & O_ACCMODE) == O_RDONLY) {
        reply_status(req, -EBADF);
        return;
    }
    append = !fi->writepage && (handle->flags & O_APPEND);
    error = ntfs_node_stat(volume, handle->node, &attributes);
    if (!error && append)
        offset = attributes.st_size;
    if (!error && (offset < 0 || size > relief_ntfs_max_write() || size > (uint64_t)(INT64_MAX - offset)))
        error = -EFBIG;
    if (!error)
        error = ntfs_mutable(volume, handle->node, append);
    if (!error)
        error = ntfs_mutation(volume);
    if (!error && size)
        error = drop_privileges(req, handle->node, &attributes, false);
    if (!error && size)
        error = ntfs_rs_writer_write(NTFS_WRITE_ARGS(volume), handle->node->reference,
                                     (uint64_t)offset, (const unsigned char *)buffer, size);
    if (!error && (handle->flags & (O_SYNC | O_DSYNC)))
        error = ntfs_volume_sync(volume);
    if (error)
        reply_status(req, error);
    else
        fuse_reply_write(req, size);
}

/**
 * @brief Flush journal and device while preserving independent open lifetime.
 * @param req Flush request.
 * @param ino Node ID.
 * @param fi Open descriptor.
 */
static void fs_flush(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    reply_status(req, find_handle(volume, ino, fi) ? ntfs_volume_sync(volume) : -EBADF);
}

/**
 * @brief Synchronize file or directory metadata and its ordered journal.
 * @param req Fsync request.
 * @param ino Node ID.
 * @param datasync Select data-only synchronization, satisfied by full checkpoint.
 * @param fi Open descriptor.
 */
static void fs_fsync(fuse_req_t req, fuse_ino_t ino, int datasync, struct fuse_file_info *fi)
{
    (void)datasync;
    fs_flush(req, ino, fi);
}

/**
 * @brief Release one handle, close USN reasons and collect reference-free orphans.
 * @param req Release request.
 * @param ino Node ID.
 * @param fi Open descriptor to consume.
 */
static void fs_release(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_handle *handle = find_handle(volume, ino, fi);
    reply_status(req, handle ? ntfs_handle_close(volume, handle) : -EBADF);
}

/**
 * @brief Remove a name while pinning its generation through all kernel references.
 * @param req Namespace removal request.
 * @param parent Parent node ID.
 * @param name Entry to remove.
 * @param directory Select rmdir type checking.
 */
static void remove_node(fuse_req_t req, fuse_ino_t parent, const char *name, bool directory)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *parent_node = request_node(req, parent), *node = NULL;
    struct stat attributes;
    int error, outcome = 0;
    if (!parent_node)
        return;
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
        reply_status(req, -EINVAL);
        return;
    }
    error = directory_access(req, parent_node, X_OK);
    if (!error)
        error = named_node(volume, parent_node, name, &node);
    if (!error)
        error = ntfs_node_stat(volume, node, &attributes);
    if (!error && directory != !!S_ISDIR(attributes.st_mode))
        error = directory ? -ENOTDIR : -EISDIR;
    if (!error)
        error = may_remove(req, parent_node, node);
    if (!error)
        error = ntfs_mutation(volume);
    if (!error)
        error = ntfs_rs_writer_unlink(NTFS_WRITE_ARGS(volume), parent_node->reference, node->reference,
                                      (const unsigned char *)name, strlen(name), 1, &outcome, 1);
    if (!error && outcome == 3)
        ntfs_node_orphan(node, directory ? parent_node : NULL);
    reply_status(req, error);
    collect_node(volume, node);
}

/** @brief Unlink a nondirectory. @param req Request. @param parent Parent ID. @param name Entry name. */
static void fs_unlink(fuse_req_t req, fuse_ino_t parent, const char *name)
{
    remove_node(req, parent, name, false);
}

/** @brief Remove an empty directory. @param req Request. @param parent Parent ID. @param name Entry name. */
static void fs_rmdir(fuse_req_t req, fuse_ino_t parent, const char *name)
{
    remove_node(req, parent, name, true);
}

/**
 * @brief Atomically move, replace or exchange names using one native namespace transaction.
 * @param req Rename request.
 * @param parent Source parent ID.
 * @param name Source Linux byte name.
 * @param new_parent Destination parent ID.
 * @param new_name Destination Linux byte name.
 * @param flags Zero, RENAME_NOREPLACE or RENAME_EXCHANGE.
 */
static void fs_rename(fuse_req_t req, fuse_ino_t parent, const char *name,
                       fuse_ino_t new_parent, const char *new_name, unsigned int flags)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *old_directory = request_node(req, parent), *new_directory;
    struct ntfs_node *node = NULL, *victim = NULL;
    struct stat source_stat, victim_stat;
    bool exchange = flags == RENAME_EXCHANGE;
    int error, outcome = 0;
    if (!old_directory)
        return;
    new_directory = request_node(req, new_parent);
    if (!new_directory)
        return;
    if ((flags && flags != RENAME_NOREPLACE && !exchange) ||
        !strcmp(name, ".") || !strcmp(name, "..") ||
        !strcmp(new_name, ".") || !strcmp(new_name, "..")) {
        reply_status(req, -EINVAL);
        return;
    }
    if (strlen(new_name) > 255) {
        reply_status(req, -ENAMETOOLONG);
        return;
    }
    error = directory_access(req, old_directory, X_OK);
    if (!error)
        error = directory_access(req, new_directory, W_OK | X_OK);
    if (!error)
        error = named_node(volume, old_directory, name, &node);
    if (!error)
        error = may_remove(req, old_directory, node);
    if (!error)
        error = ntfs_mutable(volume, new_directory, true);
    if (!error) {
        error = named_node(volume, new_directory, new_name, &victim);
        if (error == -ENOENT && !exchange)
            error = 0;
        if (!error && victim && flags == RENAME_NOREPLACE)
            error = -EEXIST;
    }
    if (!error && victim == node)
        goto done;
    if (!error && victim) {
        error = ntfs_node_stat(volume, node, &source_stat);
        if (!error)
            error = ntfs_node_stat(volume, victim, &victim_stat);
        if (!error && !exchange && !!S_ISDIR(source_stat.st_mode) != !!S_ISDIR(victim_stat.st_mode))
            error = S_ISDIR(source_stat.st_mode) ? -ENOTDIR : -EISDIR;
        if (!error)
            error = may_remove(req, new_directory, victim);
    }
    if (!error)
        error = ntfs_mutation(volume);
    if (!error)
        error = ntfs_rs_writer_reserve(NTFS_WRITE_ARGS(volume));
    if (!error) {
        int target = exchange ? 2 : victim ? 1 : 0;
        error = ntfs_rs_writer_rename(NTFS_WRITE_ARGS(volume), old_directory->reference, node->reference,
                                      (const unsigned char *)name, strlen(name), new_directory->reference,
                                      (const unsigned char *)new_name, strlen(new_name), target,
                                      victim ? victim->reference : 0, &outcome, 1, NULL, 0, NULL, 0, 0, 0, NULL, 0);
    }
    if (!error) {
        node->parent_reference = new_directory->reference;
        if (exchange)
            victim->parent_reference = old_directory->reference;
        else if (victim && outcome == 3)
            ntfs_node_orphan(victim, S_ISDIR(victim_stat.st_mode) ? new_directory : NULL);
    }
done:
    reply_status(req, error);
    if (victim != node)
        collect_node(volume, victim);
    collect_node(volume, node);
}

/**
 * @brief Publish another name for the same sequence-qualified inode.
 * @param req Link request.
 * @param ino Existing node ID.
 * @param parent Destination directory ID.
 * @param name New name.
 */
static void fs_link(fuse_req_t req, fuse_ino_t ino, fuse_ino_t parent, const char *name)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = request_node(req, ino), *directory;
    struct stat attributes;
    int error;
    if (!node)
        return;
    directory = request_node(req, parent);
    if (!directory)
        return;
    error = directory_access(req, directory, W_OK | X_OK);
    if (!error)
        error = ntfs_node_stat(volume, node, &attributes);
    if (!error && (S_ISDIR(attributes.st_mode) || node->orphan))
        error = -EPERM;
    if (!error && fuse_req_ctx(req)->uid != attributes.st_uid &&
        !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_FOWNER))) {
        if (!S_ISREG(attributes.st_mode) || (attributes.st_mode & S_ISUID) ||
            (attributes.st_mode & (S_ISGID | S_IXGRP)) == (S_ISGID | S_IXGRP))
            error = -EPERM;
        else
            error = ntfs_access(req, node, R_OK | W_OK) ? -EPERM : 0;
    }
    if (!error)
        error = ntfs_mutable(volume, node, false);
    if (!error)
        error = ntfs_mutable(volume, directory, true);
    if (!error)
        error = ntfs_mutation(volume);
    if (!error)
        error = ntfs_rs_writer_reserve(NTFS_WRITE_ARGS(volume));
    if (!error)
        error = ntfs_rs_writer_link(NTFS_WRITE_ARGS(volume), node->reference, directory->reference,
                                    (const unsigned char *)name, strlen(name), 1);
    if (error)
        reply_status(req, error);
    else
        reply_entry(req, node);
}

/** One bounded directory reply uses stable per-stream cookies. */
struct directory_reply {
    fuse_req_t req;
    struct ntfs_handle *handle;
    char *buffer;
    size_t size;
    size_t used;
};

/**
 * @brief Add a checked directory name and remember its immutable resume key.
 * @param context Directory reply builder.
 * @param name Borrowed Linux byte name.
 * @param length Name byte count.
 * @param reference Complete MFT reference.
 * @param ordinal Core enumeration ordinal.
 * @param kind POSIX inode type bits.
 * @param key Borrowed UTF-16 index key.
 * @param key_length Key byte count.
 * @return Zero to continue, one when full or negative errno.
 */
static int emit_directory(void *context, const unsigned char *name, size_t length,
                           uint64_t reference, uint64_t ordinal, uint32_t kind,
                           const unsigned char *key, size_t key_length)
{
    struct directory_reply *reply = context;
    struct ntfs_handle *handle = reply->handle;
    struct stat attributes = {.st_ino = reference, .st_mode = kind};
    char terminated[256];
    size_t needed, index;
    (void)ordinal;
    if (!length || length > 255 || !key_length || key_length > 510 || (key_length & 1))
        return -EIO;
    memcpy(terminated, name, length);
    terminated[length] = 0;
    needed = fuse_add_direntry(reply->req, NULL, 0, terminated, &attributes, 0);
    if (needed > reply->size - reply->used)
        return 1;
    for (index = 0; index < handle->cookie_count; index++) {
        if (handle->cookies[index].length == key_length && !memcmp(handle->cookies[index].key, key, key_length))
            break;
    }
    if (index == handle->cookie_count) {
        if (index == handle->cookie_capacity) {
            size_t capacity = handle->cookie_capacity ? handle->cookie_capacity * 2 : 32;
            struct ntfs_directory_cookie *cookies;
            if (capacity < handle->cookie_capacity || capacity > SIZE_MAX / sizeof(*cookies))
                return -EOVERFLOW;
            cookies = realloc(handle->cookies, capacity * sizeof(*cookies));
            if (!cookies)
                return -ENOMEM;
            handle->cookies = cookies;
            handle->cookie_capacity = capacity;
        }
        memcpy(handle->cookies[index].key, key, key_length);
        handle->cookies[index].length = key_length;
        handle->cookie_count++;
    }
    if (index > INT64_MAX - 3)
        return -EOVERFLOW;
    fuse_add_direntry(reply->req, reply->buffer + reply->used, reply->size - reply->used,
                      terminated, &attributes, (off_t)index + 3);
    reply->used += needed;
    return 0;
}

/**
 * @brief Enumerate dots and native entries with seekable key-based cookies.
 * @param req Readdir request.
 * @param ino Directory node ID.
 * @param size Reply byte capacity.
 * @param offset Cookie returned by an earlier entry, or zero for rewind.
 * @param fi Open directory handle.
 */
static void fs_readdir(fuse_req_t req, fuse_ino_t ino, size_t size, off_t offset, struct fuse_file_info *fi)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_handle *handle = find_handle(volume, ino, fi);
    struct directory_reply reply = {.req = req, .handle = handle, .size = size};
    struct stat attributes = {.st_mode = S_IFDIR};
    const unsigned char *resume = NULL;
    unsigned char resume_key[510];
    size_t resume_length = 0;
    int error = 0;
    if (!handle || !handle->directory) {
        reply_status(req, -EBADF);
        return;
    }
    if (offset < 0 || (offset > 2 && (uint64_t)(offset - 3) >= handle->cookie_count)) {
        reply_status(req, -EINVAL);
        return;
    }
    if (size > NTFS_IO_SIZE)
        reply.size = size = NTFS_IO_SIZE;
    reply.buffer = malloc(size ? size : 1);
    if (!reply.buffer) {
        reply_status(req, -ENOMEM);
        return;
    }
    for (off_t dot = offset; dot < 2; dot++) {
        size_t needed;
        attributes.st_ino = dot ? handle->node->parent_reference : handle->node->reference;
        needed = fuse_add_direntry(req, reply.buffer + reply.used, size - reply.used,
                                   dot ? ".." : ".", &attributes, dot + 1);
        if (needed > size - reply.used)
            goto done;
        reply.used += needed;
    }
    if (offset > 2) {
        resume_length = handle->cookies[offset - 3].length;
        memcpy(resume_key, handle->cookies[offset - 3].key, resume_length);
        resume = resume_key;
    }
    error = ntfs_rs_readdir(volume->boot, 512, volume, ntfs_device_read, volume->lookup,
                            ntfs_rs_lookup_scratch_size(), handle->node->reference, 0,
                            resume, resume_length, ntfs_rs_visibility_bits(true, true, false),
                            NULL, &reply, emit_directory);
done:
    if (error && !reply.used)
        reply_status(req, error);
    else
        fuse_reply_buf(req, reply.buffer, reply.used);
    free(reply.buffer);
}

/**
 * @brief Authorize supported extended-attribute namespaces.
 * @param req Current xattr request.
 * @param node Target inode.
 * @param name Full Linux xattr name.
 * @param write Whether modifying the attribute.
 * @return Zero or negative errno.
 */
static int xattr_access(fuse_req_t req, struct ntfs_node *node, const char *name, bool write)
{
    struct stat attributes;
    int error;
    if (!*name || strlen(name) > 255)
        return -ERANGE;
    if (!strcmp(name, ACL_ACCESS) || !strcmp(name, ACL_DEFAULT))
        return 0;
    if (!strncmp(name, "trusted.", 8))
        return ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_SYS_ADMIN) ? 0 : write ? -EPERM : -ENODATA;
    if (!strncmp(name, "security.", 9)) {
        unsigned int capability = !strcmp(name, FILE_CAPABILITY) ? CAP_SETFCAP : CAP_SYS_ADMIN;
        return !write || (ntfs_request_capabilities(req) & NTFS_CAP_MASK(capability)) ? 0 : -EPERM;
    }
    if (strncmp(name, "user.", 5))
        return -EOPNOTSUPP;
    error = ntfs_node_stat(fuse_req_userdata(req), node, &attributes);
    if (error)
        return error;
    if (!S_ISREG(attributes.st_mode) && !S_ISDIR(attributes.st_mode))
        return -EPERM;
    if (write && (attributes.st_mode & S_ISVTX) && fuse_req_ctx(req)->uid != attributes.st_uid &&
        !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_FOWNER)))
        return -EPERM;
    return ntfs_access(req, node, write ? W_OK : R_OK);
}

/**
 * @brief Read the on-disk Windows attribute word for the compatibility xattr.
 * @param volume Session owning the stat work buffer.
 * @param node Sequence-qualified file or directory.
 * @param attributes Receives the native attribute bits.
 * @return Zero or negative errno.
 */
static int ntfs_attributes(struct ntfs_volume *volume, const struct ntfs_node *node,
                           uint32_t *attributes)
{
    struct ntfs_rs_node info;
    int error = ntfs_rs_stat(volume->boot, 512, volume, ntfs_device_read, volume->ea,
                             ntfs_rs_ea_scratch_size(), node->reference & NTFS_NUMBER_MASK,
                             node->reference >> 48, &info);
    if (!error)
        *attributes = info.attributes;
    return error;
}

/**
 * @brief Journal Windows attributes and ctime, allowing compression inheritance on directories.
 * @param req Attribute request supplying authorization credentials.
 * @param node Sequence-qualified object to modify.
 * @param name Attribute alias selecting byte order.
 * @param value Readable four-byte Windows attribute word.
 * @param size Value length.
 * @param flags Linux create/replace policy.
 * @param remove True when asked to delete this permanent attribute.
 * @return Zero or negative errno before publishing a rejected change.
 */
static int set_ntfs_attributes(fuse_req_t req, struct ntfs_node *node, const char *name,
                               const void *value, size_t size, int flags, bool remove)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct stat attributes;
    uint32_t before, requested, mask;
    uint64_t times[4] = {0, 0, ntfs_rs_change_time(), 0};
    int error;
    if (remove)
        return -EOPNOTSUPP;
    if (flags & XATTR_CREATE)
        return -EEXIST;
    if (size != sizeof(requested))
        return -EINVAL;
    error = ntfs_node_stat(volume, node, &attributes);
    if (error)
        return error;
    if (fuse_req_ctx(req)->uid != attributes.st_uid &&
        !(ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_FOWNER)))
        return -EPERM;
    memcpy(&requested, value, sizeof(requested));
    requested = !strcmp(name, NTFS_ATTRIBUTES_BE) ? be32toh(requested) : le32toh(requested);
    error = ntfs_attributes(volume, node, &before);
    if (error)
        return error;
    mask = before ^ requested;
    if (mask & ~(NTFS_SET_ATTRIBUTES | (S_ISDIR(attributes.st_mode) ? NTFS_COMPRESSED : 0)))
        return -EOPNOTSUPP;
    error = ntfs_mutable(volume, node, false);
    if (!error)
        error = ntfs_mutation(volume);
    if (!error)
        error = ntfs_rs_writer_set_times(NTFS_WRITE_ARGS(volume), node->reference, times, 4, mask, requested);
    return error;
}

/**
 * @brief Return an EA's required size or exact value with Linux ERANGE handling.
 * @param req Getxattr request.
 * @param ino Target node ID.
 * @param name Full Linux xattr name.
 * @param size Destination capacity, zero for a size query.
 */
static void fs_getxattr(fuse_req_t req, fuse_ino_t ino, const char *name, size_t size)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = request_node(req, ino);
    unsigned char *buffer = NULL;
    int result;
    if (!node)
        return;
    if (!strcmp(name, NTFS_ATTRIBUTES) || !strcmp(name, NTFS_ATTRIBUTES_BE)) {
        uint32_t attributes;
        result = ntfs_access(req, node, R_OK);
        if (!result)
            result = ntfs_attributes(volume, node, &attributes);
        if (result)
            reply_status(req, result);
        else if (!size)
            fuse_reply_xattr(req, sizeof(attributes));
        else if (size < sizeof(attributes))
            reply_status(req, -ERANGE);
        else {
            attributes = !strcmp(name, NTFS_ATTRIBUTES_BE) ? htobe32(attributes) : htole32(attributes);
            fuse_reply_buf(req, (const char *)&attributes, sizeof(attributes));
        }
        return;
    }
    result = xattr_access(req, node, name, false);
    if (result)
        goto done;
    if (size) {
        buffer = malloc(size > 65535 ? 65535 : size);
        if (!buffer) {
            result = -ENOMEM;
            goto done;
        }
    }
    result = ntfs_rs_get_ea(volume->boot, volume, ntfs_device_read, volume->ea, node->reference,
                            (const unsigned char *)name, strlen(name), buffer, size > 65535 ? 65535 : size);
done:
    if (result < 0)
        reply_status(req, result);
    else if (!size)
        fuse_reply_xattr(req, (size_t)result);
    else
        fuse_reply_buf(req, (const char *)buffer, (size_t)result);
    free(buffer);
}

/**
 * @brief Set or remove an authorized xattr, updating access ACL mode atomically.
 * @param req Mutation request.
 * @param ino Target node ID.
 * @param name Full Linux xattr name.
 * @param value Readable value, unused for removal.
 * @param size Value byte count.
 * @param flags Linux XATTR_CREATE or XATTR_REPLACE.
 * @param remove Delete the named attribute.
 */
static void change_xattr(fuse_req_t req, fuse_ino_t ino, const char *name, const void *value,
                          size_t size, int flags, bool remove)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = request_node(req, ino);
    int error;
    if (!node)
        return;
    if (size > 65535 || (flags & ~3) || flags == 3) {
        reply_status(req, size > 65535 ? -E2BIG : -EINVAL);
        return;
    }
    if (!strcmp(name, NTFS_ATTRIBUTES) || !strcmp(name, NTFS_ATTRIBUTES_BE)) {
        reply_status(req, set_ntfs_attributes(req, node, name, value, size, flags, remove));
        return;
    }
    error = xattr_access(req, node, name, true);
    if (!error && (!strcmp(name, ACL_ACCESS) || !strcmp(name, ACL_DEFAULT)))
        error = ntfs_acl_set(req, node, name, value, size, flags, remove);
    else if (!error) {
        error = ntfs_mutable(volume, node, false);
        if (!error)
            error = ntfs_mutation(volume);
        if (!error)
            error = ntfs_rs_writer_set_ea(NTFS_WRITE_ARGS(volume), node->reference,
                                          (const unsigned char *)name, strlen(name), value,
                                          size, remove, (uint32_t)flags, UINT32_MAX);
    }
    reply_status(req, error);
}

/** @brief Store an xattr. @param req Request. @param ino Node ID. @param name Xattr name. @param value Value bytes. @param size Byte count. @param flags Create/replace flags. */
static void fs_setxattr(fuse_req_t req, fuse_ino_t ino, const char *name, const char *value, size_t size, int flags)
{
    change_xattr(req, ino, name, value, size, flags, false);
}

/** @brief Delete an xattr. @param req Request. @param ino Node ID. @param name Xattr name. */
static void fs_removexattr(fuse_req_t req, fuse_ino_t ino, const char *name)
{
    change_xattr(req, ino, name, NULL, 0, 0, true);
}

/**
 * @brief List visible Linux EAs while withholding privileged trusted names.
 * @param req Listxattr request.
 * @param ino Node ID.
 * @param size Reply capacity, zero for a size query.
 */
static void fs_listxattr(fuse_req_t req, fuse_ino_t ino, size_t size)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct ntfs_node *node = request_node(req, ino);
    unsigned char *buffer;
    size_t used = 0;
    bool trusted;
    int result;
    if (!node)
        return;
    result = ntfs_rs_list_ea(volume->boot, volume, ntfs_device_read, volume->ea, node->reference, NULL, 0);
    if (result < 0) {
        reply_status(req, result);
        return;
    }
    buffer = malloc(result ? (size_t)result : 1);
    if (!buffer) {
        reply_status(req, -ENOMEM);
        return;
    }
    result = ntfs_rs_list_ea(volume->boot, volume, ntfs_device_read, volume->ea,
                             node->reference, buffer, (size_t)result);
    if (result < 0)
        goto done;
    trusted = (ntfs_request_capabilities(req) & NTFS_CAP_MASK(CAP_SYS_ADMIN)) != 0;
    for (size_t at = 0; at < (size_t)result;) {
        const char *name = (const char *)buffer + at;
        size_t length = strnlen(name, (size_t)result - at);
        if (length == (size_t)result - at) {
            result = -EIO;
            goto done;
        }
        if ((!strncmp(name, "user.", 5) || !strncmp(name, "security.", 9) ||
             !strcmp(name, ACL_ACCESS) || !strcmp(name, ACL_DEFAULT) ||
             (trusted && !strncmp(name, "trusted.", 8)))) {
            memmove(buffer + used, name, length + 1);
            used += length + 1;
        }
        at += length + 1;
    }
    if (size && size < used)
        result = -ERANGE;
done:
    if (result < 0)
        reply_status(req, result);
    else if (!size)
        fuse_reply_xattr(req, used);
    else
        fuse_reply_buf(req, (const char *)buffer, used);
    free(buffer);
}

/**
 * @brief Report checked cluster allocation including staged transaction overlays.
 * @param req Statfs request.
 * @param ino Target node ID supplied by FUSE.
 */
static void fs_statfs(fuse_req_t req, fuse_ino_t ino)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct statvfs attributes = {0};
    uint64_t space[3];
    int error;
    (void)ino;
    error = ntfs_rs_space(volume->boot, volume, ntfs_device_read, volume->read_space, volume->read_size, space);
    if (error) {
        reply_status(req, error);
        return;
    }
    attributes.f_blocks = space[0];
    attributes.f_bfree = attributes.f_bavail = space[1];
    attributes.f_bsize = attributes.f_frsize = space[2];
    attributes.f_namemax = 255;
    attributes.f_flag = volume->readonly ? ST_RDONLY : 0;
    fuse_reply_statfs(req, &attributes);
}

static const struct fuse_lowlevel_ops operations = {
    .init = fs_init,
    .destroy = fs_destroy,
    .lookup = fs_lookup,
    .forget = fs_forget,
    .getattr = fs_getattr,
    .setattr = fs_setattr,
    .readlink = fs_readlink,
    .mknod = fs_mknod,
    .mkdir = fs_mkdir,
    .unlink = fs_unlink,
    .rmdir = fs_rmdir,
    .symlink = fs_symlink,
    .rename = fs_rename,
    .link = fs_link,
    .open = fs_open,
    .read = fs_read,
    .write = fs_write,
    .flush = fs_flush,
    .release = fs_release,
    .fsync = fs_fsync,
    .opendir = fs_opendir,
    .readdir = fs_readdir,
    .releasedir = fs_release,
    .fsyncdir = fs_fsync,
    .statfs = fs_statfs,
    .setxattr = fs_setxattr,
    .getxattr = fs_getxattr,
    .listxattr = fs_listxattr,
    .removexattr = fs_removexattr,
    .access = fs_access,
    .create = fs_create,
};

/** @copydoc ntfs_fuse_run */
int ntfs_fuse_run(struct ntfs_volume *volume, const char *mountpoint, bool foreground)
{
    struct fuse_args args = FUSE_ARGS_INIT(0, NULL);
    struct fuse_session *session = NULL;
    char source[64], geometry[32], *options = NULL;
    int error = -ENOMEM;
    bool signals = false, mounted = false;
    if (volume->sector_size) {
        /* The kernel follows the daemon's held descriptor, even after hotplug
         * republishes its original /dev name for a different device. */
        snprintf(source, sizeof(source), "fsname=/proc/self/fd/%d", volume->fd);
        snprintf(geometry, sizeof(geometry), "blkdev,blksize=%u", volume->sector_size);
    } else {
        strcpy(source, "fsname=ntfs");
        geometry[0] = '\0';
    }
    if (fuse_opt_add_arg(&args, "reliefos-ntfs") ||
        fuse_opt_add_arg(&args, "-o") ||
        fuse_opt_add_opt(&options, "allow_other,nodev,nosuid,subtype=reliefos-ntfs") ||
        fuse_opt_add_opt(&options, volume->readonly ? "ro" : "rw") ||
        (volume->desktop && fuse_opt_add_opt(&options, "noexec")) ||
        (geometry[0] && fuse_opt_add_opt(&options, geometry)) ||
        fuse_opt_add_opt(&options, source) ||
        fuse_opt_add_arg(&args, options))
        goto done;
    session = fuse_session_new(&args, &operations, sizeof(operations), volume);
    if (!session) {
        error = errno ? -errno : -EIO;
        goto done;
    }
    if (fuse_session_mount(session, mountpoint)) {
        error = errno ? -errno : -EIO;
        goto done;
    }
    mounted = true;
    error = ntfs_volume_prepare(volume);
    if (error)
        goto done;
    if (fuse_set_signal_handlers(session)) {
        error = -EIO;
        goto done;
    }
    signals = true;
    if (fuse_daemonize(foreground)) {
        error = errno ? -errno : -EIO;
        goto done;
    }
    error = fuse_session_loop(session);
    if (error > 0)
        error = -EINTR;
done:
    if (signals)
        fuse_remove_signal_handlers(session);
    if (mounted)
        fuse_session_unmount(session);
    if (session)
        fuse_session_destroy(session);
    fuse_opt_free_args(&args);
    free(options);
    return error;
}
