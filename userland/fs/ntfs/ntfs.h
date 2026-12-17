/* SPDX-License-Identifier: MIT */
#ifndef RELIEFOS_NTFS_H
#define RELIEFOS_NTFS_H

#define FUSE_USE_VERSION 31
#include <fuse_lowlevel.h>
#include <linux/capability.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include "core.h"

struct ntfs_held {
    uint64_t offset;
    size_t length;
    unsigned char bytes[4096];
};

struct ntfs_node {
    struct ntfs_node *next;
    struct ntfs_node *orphan_parent;
    fuse_ino_t id;
    uint64_t reference;
    uint64_t lookups;
    uint64_t opens;
    size_t orphan_children;
    uint64_t parent_reference;
    uint32_t change_reasons;
    bool orphan;
};

struct ntfs_handle {
    struct ntfs_handle *next;
    struct ntfs_node *node;
    int flags;
    bool directory;
    uint64_t id;
    struct ntfs_directory_cookie *cookies;
    size_t cookie_count;
    size_t cookie_capacity;
};

/** Directory offsets retain keys so seeks survive insertions before a cookie. */
struct ntfs_directory_cookie {
    size_t length;
    unsigned char key[510];
};

struct ntfs_changed_range {
    uint64_t reference;
    uint64_t start;
    uint64_t end;
};

/** Mount policy. An optional desktop owner selects a read-only shared view. */
struct ntfs_mount_options {
    bool readonly;
    bool desktop;
    uid_t uid;
    gid_t gid;
};

/** A session serializes callbacks and exclusively owns its device and buffers. */
struct ntfs_volume {
    int fd;
    void *recovery;
    uint64_t bytes;
    bool readonly;
    bool desktop;
    uid_t desktop_uid;
    gid_t desktop_gid;
    unsigned int sector_size;
    bool writer_active;
    int failure;
    int unmount_error;
    unsigned char boot[512];
    void *writer;
    unsigned char *metadata;
    unsigned char *arena;
    uint64_t *journal_map;
    unsigned char *ea;
    unsigned char *lookup;
    unsigned char *security;
    unsigned char *read_space;
    size_t read_size;
    void *mapping;
    struct ntfs_held *held;
    size_t held_capacity;
    struct ntfs_changed_range *ranges;
    size_t range_capacity;
    struct ntfs_node *nodes;
    struct ntfs_handle *handles;
    fuse_ino_t next_id;
    uint64_t next_handle;
};

#define NTFS_NUMBER_MASK UINT64_C(0x0000ffffffffffff)
#define NTFS_CAP_MASK(capability) (UINT64_C(1) << (capability))
#define NTFS_WRITE_ARGS(volume) (volume)->writer, (volume), ntfs_device_read, \
    ntfs_device_write, ntfs_device_flush, (volume)->metadata

/**
 * @brief Open and lock the device before publishing its FUSE block claim.
 * @param volume Session receiving owned resources.
 * @param path Device, descriptor path, or dedicated image path.
 * @param options Mount and permission policy copied into the session.
 * @return Zero or negative errno. Failure releases all owned resources.
 */
int ntfs_volume_open(struct ntfs_volume *volume, const char *path,
                     const struct ntfs_mount_options *options);
/**
 * @brief Recover and initialize NTFS while the FUSE block claim is held.
 * @param volume Open session with no FUSE callbacks running yet.
 * @return Zero or negative errno. The caller retains responsibility for closing.
 */
int ntfs_volume_prepare(struct ntfs_volume *volume);
/**
 * @brief Reclaim eligible orphans, checkpoint and flush a live write session.
 * @param volume Exclusively owned session.
 * @return Zero or negative errno, preserving the first permanent I/O failure.
 */
int ntfs_volume_sync(struct ntfs_volume *volume);
/**
 * @brief Reclaim held orphans and publish the final clean journal checkpoint.
 * @param volume Session with no more client requests and its device still claimed.
 * @return Zero or the first finalization error, stable across repeated calls.
 */
int ntfs_volume_finish(struct ntfs_volume *volume);
/**
 * @brief Finish the journal and release all session resources.
 * @param volume Session with all FUSE requests stopped.
 * @return Zero or negative errno, including delayed writeback failure.
 */
int ntfs_volume_close(struct ntfs_volume *volume);
/**
 * @brief Close an owned handle, finish last-close metadata and collect orphans.
 * @param volume Exclusive session after outstanding requests have stopped.
 * @param handle Live session handle consumed even if writeback fails.
 * @return Zero or negative delayed writeback/reclamation error.
 */
int ntfs_handle_close(struct ntfs_volume *volume, struct ntfs_handle *handle);
/**
 * @brief Read exact device bytes with the current metadata overlay applied.
 * @param context Session pointer.
 * @param offset Device byte offset.
 * @param output Writable destination of length bytes.
 * @param length Requested byte count.
 * @return Zero or negative errno, including short device reads.
 */
int ntfs_device_read(void *context, uint64_t offset, unsigned char *output, size_t length);
/**
 * @brief Write exact raw device bytes, preserving journal publication order.
 * @param context Session pointer.
 * @param offset Device byte offset.
 * @param data Readable source of length bytes.
 * @param length Byte count.
 * @return Zero or negative errno. A failed write poisons the session.
 */
int ntfs_device_write(void *context, uint64_t offset, const unsigned char *data, size_t length);
/**
 * @brief Flush the underlying device and preserve errors across later requests.
 * @param context Session pointer.
 * @return Zero or negative errno. Failure poisons the session.
 */
int ntfs_device_flush(void *context);
/**
 * @brief Find a mount-local inode ID without changing its references.
 * @param volume Session owning nodes.
 * @param id FUSE node ID.
 * @return Borrowed node or NULL for an expired ID.
 */
struct ntfs_node *ntfs_node_find(struct ntfs_volume *volume, fuse_ino_t id);
/**
 * @brief Find a node by its complete sequence-qualified MFT reference.
 * @param volume Session owning nodes.
 * @param reference Complete MFT reference.
 * @return Borrowed node or NULL.
 */
struct ntfs_node *ntfs_node_reference(struct ntfs_volume *volume, uint64_t reference);
/**
 * @brief Allocate or find the unique node for a complete MFT reference.
 * @param volume Session owning nodes.
 * @param reference Complete MFT reference.
 * @return Borrowed node, or NULL with errno set. IDs are never reused.
 */
struct ntfs_node *ntfs_node_get(struct ntfs_volume *volume, uint64_t reference);
/**
 * @brief Allocate a mount-local node before publishing a new on-disk inode.
 * @param volume Session reserving a unique node ID.
 * @return Owned unpublished node or NULL with errno set.
 */
struct ntfs_node *ntfs_node_reserve(struct ntfs_volume *volume);
/**
 * @brief Publish a reserved node under its committed, sequence-qualified identity.
 * @param volume Session receiving ownership.
 * @param node Reserved node consumed by the session.
 * @param reference Complete reference of the newly created inode.
 */
void ntfs_node_publish(struct ntfs_volume *volume, struct ntfs_node *node, uint64_t reference);
/**
 * @brief Mark a committed nameless inode and retain a removed directory's parent.
 * @param node Node with a durable orphan marker and zero names.
 * @param directory Parent retained for a directory, or NULL for other inodes.
 */
void ntfs_node_orphan(struct ntfs_node *node, struct ntfs_node *directory);
/**
 * @brief Determine whether an inode still has a root, lookup, open or child reference.
 * @param node Live node being considered for collection.
 * @return True while an outstanding reference prevents collection.
 */
bool ntfs_node_pinned(const struct ntfs_node *node);
/**
 * @brief Reclaim an unreferenced orphan, retiring it and any newly eligible parent.
 * @param volume Exclusive session.
 * @param node Borrowed node, possibly freed by this call.
 * @return Zero or negative errno. Failed reclamation retains the node for retry.
 */
int ntfs_node_collect(struct ntfs_volume *volume, struct ntfs_node *node);
/**
 * @brief Read sequence-checked native metadata and translate Linux attributes.
 * @param volume Exclusive session.
 * @param node Live sequence-qualified node.
 * @param output Writable stat result.
 * @return Zero or negative errno.
 */
int ntfs_node_stat(struct ntfs_volume *volume, const struct ntfs_node *node, struct stat *output);
/**
 * @brief Resolve a Linux byte name relative to a live directory.
 * @param volume Exclusive session.
 * @param parent Sequence-qualified parent reference.
 * @param name NUL-terminated Linux byte name.
 * @param reference Writable complete MFT reference.
 * @return Zero or negative errno.
 */
int ntfs_lookup(struct ntfs_volume *volume, uint64_t parent, const char *name, uint64_t *reference);
/**
 * @brief Load a validated ACL EA into an owned buffer.
 * @param volume Exclusive session.
 * @param reference Complete inode reference.
 * @param name Access or default ACL xattr name.
 * @param value Receives owned bytes, or NULL when absent.
 * @param length Receives the byte count.
 * @return Zero or negative errno, including malformed stored ACLs.
 */
int ntfs_acl_load(struct ntfs_volume *volume, uint64_t reference, const char *name,
                  unsigned char **value, size_t *length);
/**
 * @brief Check POSIX ACL/mode or legacy native access against request credentials.
 * @param req Current FUSE request.
 * @param node Sequence-qualified target.
 * @param mask R_OK, W_OK and X_OK bits.
 * @return Zero or negative errno.
 */
int ntfs_access(fuse_req_t req, struct ntfs_node *node, int mask);
/**
 * @brief Determine primary or supplementary membership for a request.
 * @param req Current FUSE request.
 * @param group Target GID.
 * @return One for membership, zero for absence or negative errno.
 */
int ntfs_group_member(fuse_req_t req, gid_t group);
/**
 * @brief Read effective capabilities for a live request's matching credentials.
 * @param req Request with a kernel-supplied task ID and filesystem UID/GID.
 * @return Effective capability bits in the daemon's user namespace, or zero if unavailable.
 */
uint64_t ntfs_request_capabilities(fuse_req_t req);
/**
 * @brief Check write admission and make transaction workspace available.
 * @param volume Exclusive session.
 * @return Zero or negative errno, preserving permanent device failures.
 */
int ntfs_mutation(struct ntfs_volume *volume);
/**
 * @brief Enforce immutable and append-only Linux inode flags.
 * @param volume Exclusive session.
 * @param node Target inode.
 * @param append Whether the operation only appends data or adds a directory name.
 * @return Zero or negative errno.
 */
int ntfs_mutable(struct ntfs_volume *volume, const struct ntfs_node *node, bool append);
/**
 * @brief Atomically update mode and the access ACL mask when present.
 * @param volume Exclusive write session after authorization.
 * @param node Live target inode.
 * @param mode New permission and special bits.
 * @return Zero or negative errno.
 */
int ntfs_chmod(struct ntfs_volume *volume, struct ntfs_node *node, mode_t mode);
/**
 * @brief Validate and store a POSIX ACL and its projected mode in one transaction.
 * @param req Authorized FUSE xattr request.
 * @param node Live target inode.
 * @param name Access or default ACL xattr name.
 * @param value Readable ACL bytes for a set operation.
 * @param length Number of ACL bytes.
 * @param flags Linux XATTR_CREATE or XATTR_REPLACE flags.
 * @param remove Delete the ACL when true.
 * @return Zero or negative errno.
 */
int ntfs_acl_set(fuse_req_t req, struct ntfs_node *node, const char *name,
                 const void *value, size_t length, int flags, bool remove);
/**
 * @brief Apply umask or inherit a parent's default ACL into packed creation EAs.
 * @param req Current creation request.
 * @param parent Live parent directory.
 * @param mode Requested type and permissions, receiving effective permissions.
 * @param packed Receives an owned creation-EA buffer or NULL.
 * @param length Receives packed byte count.
 * @return Zero or negative errno.
 */
int ntfs_acl_inherit(fuse_req_t req, struct ntfs_node *parent, mode_t *mode,
                     unsigned char **packed, size_t *length);
/**
 * @brief Obtain current UTC time in NTFS units.
 * @return 100 ns intervals since 1601-01-01, or zero on clock failure.
 */
uint64_t ntfs_rs_change_time(void);
/**
 * @brief Claim the block source, initialize NTFS, and serve one FUSE session.
 * @param volume Open and locked device, with writer initialization pending.
 * @param mountpoint Existing directory.
 * @param foreground Keep the process in the foreground when true.
 * @return Zero or negative errno after FUSE resources have been released.
 */
int ntfs_fuse_run(struct ntfs_volume *volume, const char *mountpoint, bool foreground);

#endif
