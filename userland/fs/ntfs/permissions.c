/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "ntfs.h"
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ACL_USER_OBJ 0x01
#define ACL_USER 0x02
#define ACL_GROUP_OBJ 0x04
#define ACL_GROUP 0x08
#define ACL_MASK 0x10
#define ACL_OTHER 0x20
#define ACL_ACCESS "system.posix_acl_access"
#define ACL_DEFAULT "system.posix_acl_default"

/** Linux POSIX ACL xattr entries retain their little-endian wire layout. */
struct acl_entry {
    uint16_t tag;
    uint16_t permissions;
    uint32_t id;
};

/**
 * @brief Read a potentially unaligned little-endian ACL version field.
 * @param value Four readable bytes.
 * @return Host-endian version.
 */
static uint32_t acl_version(const void *value)
{
    uint32_t version;
    memcpy(&version, value, sizeof(version));
    return le32toh(version);
}

/**
 * @brief Validate canonical Linux ACL ordering, unique IDs and a required mask.
 * @param value Readable ACL wire bytes with arbitrary alignment.
 * @param length Byte count.
 * @param mode Optional mode receiving projected rwx bits.
 * @return Zero or negative EINVAL.
 */
static int acl_validate(const void *value, size_t length, mode_t *mode)
{
    size_t count;
    unsigned int stage = 0;
    uint32_t last_id = 0;
    bool named = false, mask = false, first_id = true;
    mode_t bits = 0;
    if (!value || length < 28 || length > 65535 || (length - 4) % 8 || acl_version(value) != 2)
        return -EINVAL;
    count = (length - 4) / 8;
    for (size_t i = 0; i < count; i++) {
        struct acl_entry entry;
        memcpy(&entry, (const unsigned char *)value + 4 + i * sizeof(entry), sizeof(entry));
        uint16_t tag = le16toh(entry.tag);
        uint16_t permissions = le16toh(entry.permissions);
        uint32_t id = le32toh(entry.id);
        if (permissions > 7)
            return -EINVAL;
        if (tag != ACL_USER && tag != ACL_GROUP && id != UINT32_MAX)
            return -EINVAL;
        switch (tag) {
        case ACL_USER_OBJ:
            if (i != 0)
                return -EINVAL;
            bits = permissions << 6;
            stage = 1;
            break;
        case ACL_USER:
        case ACL_GROUP:
            if ((tag == ACL_USER && stage != 1) ||
                (tag == ACL_GROUP && stage != 2) || id == UINT32_MAX ||
                (!first_id && id <= last_id))
                return -EINVAL;
            named = true;
            first_id = false;
            last_id = id;
            break;
        case ACL_GROUP_OBJ:
            if (stage != 1)
                return -EINVAL;
            bits |= permissions << 3;
            stage = 2;
            first_id = true;
            break;
        case ACL_MASK:
            if (stage != 2)
                return -EINVAL;
            bits = (bits & ~0070) | (permissions << 3);
            mask = true;
            stage = 3;
            break;
        case ACL_OTHER:
            if ((stage != 2 && stage != 3) || i + 1 != count || (named && !mask))
                return -EINVAL;
            bits |= permissions;
            stage = 4;
            break;
        default:
            return -EINVAL;
        }
    }
    if (stage != 4)
        return -EINVAL;
    if (mode)
        *mode = (*mode & ~0777) | bits;
    return 0;
}

int ntfs_acl_load(struct ntfs_volume *volume, uint64_t reference, const char *name,
                  unsigned char **value, size_t *length)
{
    int result;
    *value = NULL;
    *length = 0;
    result = ntfs_rs_get_ea(volume->boot, volume, ntfs_device_read, volume->ea,
                            reference, (const unsigned char *)name, strlen(name), NULL, 0);
    if (result == -ENODATA)
        return 0;
    if (result < 0)
        return result;
    if (result < 28 || result > 65535)
        return -EIO;
    *value = malloc((size_t)result);
    if (!*value)
        return -ENOMEM;
    *length = (size_t)result;
    result = ntfs_rs_get_ea(volume->boot, volume, ntfs_device_read, volume->ea,
                            reference, (const unsigned char *)name, strlen(name), *value, *length);
    if (result >= 0)
        result = (size_t)result == *length && !acl_validate(*value, *length, NULL) ? 0 : -EIO;
    if (result) {
        free(*value);
        *value = NULL;
        *length = 0;
    }
    return result;
}

/**
 * @brief Capture the request's primary and supplementary groups.
 * @param req Current FUSE request.
 * @param groups Receives an owned group array.
 * @return Group count including the primary group, or negative errno.
 */
static int request_groups(fuse_req_t req, gid_t **groups)
{
    int count = fuse_req_getgroups(req, 0, NULL);
    int actual;
    *groups = NULL;
    if (count < 0)
        return count;
    if (count > 65536)
        return -EOVERFLOW;
    *groups = malloc(((size_t)count + 1) * sizeof(**groups));
    if (!*groups)
        return -ENOMEM;
    (*groups)[0] = fuse_req_ctx(req)->gid;
    actual = fuse_req_getgroups(req, count, *groups + 1);
    if (actual < 0 || actual > count) {
        free(*groups);
        *groups = NULL;
        return actual < 0 ? actual : -EAGAIN;
    }
    return actual + 1;
}

/**
 * @brief Test a captured supplementary-group set.
 * @param groups Readable host-endian IDs.
 * @param count Number of IDs.
 * @param group Target GID.
 * @return True for membership.
 */
static bool group_contains(const gid_t *groups, size_t count, gid_t group)
{
    for (size_t i = 0; i < count; i++) {
        if (groups[i] == group)
            return true;
    }
    return false;
}

int ntfs_group_member(fuse_req_t req, gid_t group)
{
    gid_t *groups;
    int count;
    bool found;
    if (fuse_req_ctx(req)->gid == group)
        return 1;
    count = request_groups(req, &groups);
    if (count < 0)
        return count;
    found = group_contains(groups, (size_t)count, group);
    free(groups);
    return found;
}

/** @copydoc ntfs_request_capabilities */
uint64_t ntfs_request_capabilities(fuse_req_t req)
{
    const struct fuse_ctx *caller = fuse_req_ctx(req);
    struct stat own_ns, task_ns;
    char path[48], line[512];
    unsigned int uid = UINT32_MAX, gid = UINT32_MAX;
    unsigned long long effective = 0;
    int proc, status = -1;
    FILE *stream = NULL;
    if (caller->pid <= 0 || stat("/proc/self/ns/user", &own_ns))
        return 0;

    snprintf(path, sizeof(path), "/proc/%ld", (long)caller->pid);
    proc = open(path, O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC);
    if (proc < 0)
        return 0;
    if (!fstatat(proc, "ns/user", &task_ns, 0) &&
        own_ns.st_dev == task_ns.st_dev && own_ns.st_ino == task_ns.st_ino)
        status = openat(proc, "status", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (status >= 0)
        stream = fdopen(status, "r");
    if (stream) {
        while (fgets(line, sizeof(line), stream)) {
            if (!strncmp(line, "Uid:", 4))
                (void)sscanf(line + 4, "%*u %*u %*u %u", &uid);
            else if (!strncmp(line, "Gid:", 4))
                (void)sscanf(line + 4, "%*u %*u %*u %u", &gid);
            else if (!strncmp(line, "CapEff:", 7)) {
                (void)sscanf(line + 7, "%llx", &effective);
                break;
            }
        }
        fclose(stream);
    } else if (status >= 0) {
        close(status);
    }
    close(proc);
    return uid == caller->uid && gid == caller->gid ? effective : 0;
}

/**
 * @brief Evaluate POSIX ACL owner, named-user, group-union and other precedence.
 * @param value Validated ACL bytes.
 * @param length ACL byte count.
 * @param attributes Current ownership.
 * @param uid Caller UID.
 * @param groups Captured caller GIDs.
 * @param count Number of group IDs.
 * @param requested Requested rwx bits.
 * @return Zero or negative EACCES.
 */
static int acl_access(const unsigned char *value, size_t length, const struct stat *attributes,
                       uid_t uid, const gid_t *groups, size_t count, int requested)
{
    const struct acl_entry *entries = (const struct acl_entry *)(value + 4);
    unsigned int mask = 7, group_permissions = 0, other = 0;
    bool matched_group = false;
    int user_permissions = -1;
    for (size_t i = 0; i < (length - 4) / 8; i++) {
        unsigned int tag = le16toh(entries[i].tag);
        unsigned int permissions = le16toh(entries[i].permissions);
        uint32_t id = le32toh(entries[i].id);
        switch (tag) {
        case ACL_USER_OBJ:
            if (uid == attributes->st_uid)
                return (permissions & requested) == (unsigned int)requested ? 0 : -EACCES;
            break;
        case ACL_USER:
            if (id == uid)
                user_permissions = (int)permissions;
            break;
        case ACL_GROUP_OBJ:
            id = attributes->st_gid;
            /* fall through */
        case ACL_GROUP:
            if (group_contains(groups, count, id)) {
                matched_group = true;
                group_permissions |= permissions;
            }
            break;
        case ACL_MASK:
            mask = permissions;
            break;
        case ACL_OTHER:
            other = permissions;
            break;
        }
    }
    if (user_permissions >= 0)
        return (user_permissions & mask & requested) == (unsigned int)requested ? 0 : -EACCES;
    if (matched_group)
        return (group_permissions & mask & requested) == (unsigned int)requested ? 0 : -EACCES;
    return (other & requested) == (unsigned int)requested ? 0 : -EACCES;
}

/** @copydoc ntfs_access */
int ntfs_access(fuse_req_t req, struct ntfs_node *node, int mask)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    const struct fuse_ctx *caller = fuse_req_ctx(req);
    struct ntfs_rs_node native;
    struct stat attributes;
    unsigned char *acl;
    size_t length;
    gid_t *groups;
    int count, error, shift;
    if (mask & ~(R_OK | W_OK | X_OK))
        return -EINVAL;
    error = ntfs_node_stat(volume, node, &attributes);
    if (error || !mask)
        return error;
    if ((mask & W_OK) && volume->readonly)
        return -EROFS;
    if (volume->desktop)
        return !(mask & X_OK) || S_ISDIR(attributes.st_mode) ? 0 : -EACCES;
    count = request_groups(req, &groups);
    if (count < 0)
        return count;
    error = ntfs_acl_load(volume, node->reference, ACL_ACCESS, &acl, &length);
    if (error)
        goto out;
    if (acl) {
        error = acl_access(acl, length, &attributes, caller->uid, groups, (size_t)count, mask);
        free(acl);
        goto out;
    }
    error = ntfs_rs_stat(volume->boot, 512, volume, ntfs_device_read, volume->ea,
                         ntfs_rs_ea_scratch_size(), node->reference & NTFS_NUMBER_MASK,
                         node->reference >> 48, &native);
    if (error)
        goto out;
    if (native.mode == UINT32_MAX) {
        error = ntfs_rs_load_security(volume->boot, 512, volume, ntfs_device_read,
                                      volume->security, ntfs_rs_security_scratch_size(), node->reference);
        if (error >= 0)
            error = relief_ntfs_access(volume->security, (size_t)error, caller->uid,
                                       groups, (size_t)count,
                                       ((mask & R_OK) ? 1 : 0) | ((mask & W_OK) ? 2 : 0) |
                                       ((mask & X_OK) ? 0x20 : 0));
        goto out;
    }
    shift = caller->uid == attributes.st_uid ? 6 :
            group_contains(groups, (size_t)count, attributes.st_gid) ? 3 : 0;
    error = ((attributes.st_mode >> shift) & mask) == (mode_t)mask ? 0 : -EACCES;
out:
    free(groups);
    if (error == -EACCES) {
        uint64_t capabilities = ntfs_request_capabilities(req);
        bool directory = S_ISDIR(attributes.st_mode);
        if ((capabilities & NTFS_CAP_MASK(CAP_DAC_OVERRIDE)) &&
            (directory || !(mask & X_OK) || (attributes.st_mode & 0111)))
            return 0;
        if ((capabilities & NTFS_CAP_MASK(CAP_DAC_READ_SEARCH)) &&
            !(mask & W_OK) && (directory || !(mask & X_OK)))
            return 0;
    }
    return error;
}

int ntfs_mutation(struct ntfs_volume *volume)
{
    if (volume->readonly || !volume->writer_active)
        return -EROFS;
    if (volume->failure)
        return volume->failure;
    return ntfs_rs_writer_make_room(NTFS_WRITE_ARGS(volume));
}

int ntfs_mutable(struct ntfs_volume *volume, const struct ntfs_node *node, bool append)
{
    struct ntfs_rs_node info;
    int error = ntfs_rs_stat(volume->boot, 512, volume, ntfs_device_read, volume->ea,
                             ntfs_rs_ea_scratch_size(), node->reference & NTFS_NUMBER_MASK,
                             node->reference >> 48, &info);
    if (error)
        return error;
    return (info.linux_flags & FS_IMMUTABLE_FL) ||
           ((info.linux_flags & FS_APPEND_FL) && !append) ? -EPERM : 0;
}

int ntfs_chmod(struct ntfs_volume *volume, struct ntfs_node *node, mode_t mode)
{
    unsigned char *value;
    size_t length;
    bool has_mask = false;
    struct acl_entry *entries;
    int error = ntfs_acl_load(volume, node->reference, ACL_ACCESS, &value, &length);
    if (error)
        return error;
    if (!value)
        return ntfs_rs_writer_mode(NTFS_WRITE_ARGS(volume), node->reference, mode & 07777);
    entries = (struct acl_entry *)(value + 4);
    for (size_t i = 0; i < (length - 4) / 8; i++)
        has_mask |= le16toh(entries[i].tag) == ACL_MASK;
    for (size_t i = 0; i < (length - 4) / 8; i++) {
        uint16_t tag = le16toh(entries[i].tag);
        if (tag == ACL_USER_OBJ)
            entries[i].permissions = htole16((mode >> 6) & 7);
        if (tag == ACL_OTHER)
            entries[i].permissions = htole16(mode & 7);
        if (tag == ACL_MASK || (tag == ACL_GROUP_OBJ && !has_mask))
            entries[i].permissions = htole16((mode >> 3) & 7);
    }
    error = ntfs_rs_writer_set_ea(NTFS_WRITE_ARGS(volume), node->reference,
                                  (const unsigned char *)ACL_ACCESS, strlen(ACL_ACCESS),
                                  value, length, 0, 0, mode & 07777);
    free(value);
    return error;
}

int ntfs_acl_set(fuse_req_t req, struct ntfs_node *node, const char *name,
                 const void *value, size_t length, int flags, bool remove)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    struct stat attributes;
    mode_t mode;
    uint32_t new_mode = UINT32_MAX;
    int error = ntfs_node_stat(volume, node, &attributes);
    bool access = !strcmp(name, ACL_ACCESS);
    if (error)
        return error;
    uint64_t capabilities = ntfs_request_capabilities(req);
    if (fuse_req_ctx(req)->uid != attributes.st_uid && !(capabilities & NTFS_CAP_MASK(CAP_FOWNER)))
        return -EPERM;
    if (S_ISLNK(attributes.st_mode))
        return -EOPNOTSUPP;
    if (!access && !S_ISDIR(attributes.st_mode))
        return remove ? -ENODATA : -EACCES;
    mode = attributes.st_mode;
    if (!remove) {
        error = acl_validate(value, length, access ? &mode : NULL);
        if (error)
            return error;
        if (access) {
            if ((mode & S_ISGID) && !(capabilities & NTFS_CAP_MASK(CAP_FSETID))) {
                error = ntfs_group_member(req, attributes.st_gid);
                if (error < 0)
                    return error;
                if (!error)
                    mode &= ~S_ISGID;
            }
            new_mode = mode & 07777;
        }
    }
    error = ntfs_mutable(volume, node, false);
    if (!error)
        error = ntfs_mutation(volume);
    if (error)
        return error;
    return ntfs_rs_writer_set_ea(NTFS_WRITE_ARGS(volume), node->reference,
                                 (const unsigned char *)name, strlen(name), value,
                                 remove ? 0 : length, remove, (uint32_t)flags, new_mode);
}

/**
 * @brief Append one ACL to a sufficiently large creation-EA buffer.
 * @param output Writable destination for four header bytes plus name and value.
 * @param name NUL-terminated EA name.
 * @param value Readable ACL bytes.
 * @param length ACL byte count, at most 65535.
 * @return Number of bytes appended.
 */
static size_t pack_acl(unsigned char *output, const char *name, const unsigned char *value, size_t length)
{
    size_t name_length = strlen(name);
    output[0] = (unsigned char)name_length;
    output[1] = (unsigned char)(name_length >> 8);
    output[2] = (unsigned char)length;
    output[3] = (unsigned char)(length >> 8);
    memcpy(output + 4, name, name_length);
    memcpy(output + 4 + name_length, value, length);
    return 4 + name_length + length;
}

int ntfs_acl_inherit(fuse_req_t req, struct ntfs_node *parent, mode_t *mode,
                     unsigned char **packed, size_t *length)
{
    struct ntfs_volume *volume = fuse_req_userdata(req);
    unsigned char *value;
    size_t size;
    struct acl_entry *entries;
    bool mask = false;
    int error;
    *packed = NULL;
    *length = 0;
    if (S_ISLNK(*mode))
        return 0;
    error = ntfs_acl_load(volume, parent->reference, ACL_DEFAULT, &value, &size);
    if (error)
        return error;
    if (!value) {
        *mode &= ~fuse_req_ctx(req)->umask;
        return 0;
    }
    *packed = malloc(2 * (4 + sizeof(ACL_DEFAULT) + size));
    if (!*packed) {
        free(value);
        return -ENOMEM;
    }
    if (S_ISDIR(*mode))
        *length = pack_acl(*packed, ACL_DEFAULT, value, size);
    entries = (struct acl_entry *)(value + 4);
    for (size_t i = 0; i < (size - 4) / 8; i++)
        mask |= le16toh(entries[i].tag) == ACL_MASK;
    for (size_t i = 0; i < (size - 4) / 8; i++) {
        uint16_t tag = le16toh(entries[i].tag);
        uint16_t permissions = le16toh(entries[i].permissions);
        if (tag == ACL_USER_OBJ)
            permissions &= (*mode >> 6) & 7;
        if (tag == ACL_OTHER)
            permissions &= *mode & 7;
        if (tag == ACL_MASK || (tag == ACL_GROUP_OBJ && !mask))
            permissions &= (*mode >> 3) & 7;
        entries[i].permissions = htole16(permissions);
    }
    error = acl_validate(value, size, mode);
    if (!error && mask)
        *length += pack_acl(*packed + *length, ACL_ACCESS, value, size);
    free(value);
    if (error) {
        free(*packed);
        *packed = NULL;
        *length = 0;
    }
    return error;
}
