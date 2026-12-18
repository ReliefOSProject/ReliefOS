/* SPDX-License-Identifier: MIT OR GPL-2.0-only */
/* SlateNTFS C ABI, matching a347d91c7dd356c5db4e5894c911d847026902b3.
 * All callbacks are synchronous. The single-threaded session owns every
 * state pointer and its correctly sized workspaces until writer_finish.
 */
#ifndef RELIEFOS_NTFS_CORE_H
#define RELIEFOS_NTFS_CORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
struct ntfs_rs_node {
	uint64_t file_reference;
	uint64_t data_size;
	uint32_t flags;
	uint32_t mode;
	uint32_t links;
	uint32_t attributes;
	uint64_t times[4]; /* creation, modification, MFT change, access */
	uint64_t allocated;
	uint32_t reparse_tag;
	uint32_t reserved;
    uint32_t linux_flags;
	uint32_t security_id; /* $Secure ID that alone determines the descriptor, or 0 */
};

typedef int (*ntfs_rs_read_t)(void *, uint64_t, unsigned char *, size_t);
typedef int (*ntfs_rs_write_t)(void *, uint64_t, const unsigned char *, size_t);
typedef int (*ntfs_rs_flush_t)(void *);

/* C callbacks linked from the Rust adapter. */
int ntfs_rs_hold_at(void *, uint64_t, const unsigned char *, size_t, int);
size_t ntfs_rs_table_copy(void *, unsigned char *, size_t);
uint64_t ntfs_rs_table_epoch(void *);
void ntfs_rs_table_drop(void *);
void ntfs_rs_table_store(void *, const unsigned char *, size_t, uint64_t, uint64_t, uint64_t);
void ntfs_rs_release_at(void *, uint64_t, size_t);
int ntfs_rs_write_data_at(void *, uint64_t, const unsigned char *, size_t);

/* NTFS interpretation belongs to ntfs_parser.rs and writer.rs. */
extern uint32_t ntfs_rs_default_visibility(void);
extern uint32_t ntfs_rs_visibility_bits(bool hidden, bool system, bool metadata);
extern size_t ntfs_rs_probe_scratch_size(void);
extern int ntfs_rs_probe(const unsigned char *data, size_t length, void *context,
			 ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length);
extern int ntfs_rs_stat(const unsigned char *data, size_t length, void *context,
			ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length,
			uint64_t number, uint16_t sequence, struct ntfs_rs_node *output);
extern int ntfs_rs_read_file(const unsigned char *data, size_t length, void *context,
			     ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length,
			     uint64_t reference, uint64_t offset, unsigned char *output, size_t output_length);
extern int ntfs_rs_read_efs(const unsigned char *data, size_t length, void *context,
			     ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length,
			     uint64_t reference, uint64_t offset, unsigned char *output, size_t output_length);
extern int ntfs_rs_read_scratch_size(const unsigned char *, size_t);
/* Same scratch as read_file; emit gets logical, physical, length and FIEMAP flags. */
extern int ntfs_rs_map_file(const unsigned char *boot, void *context, ntfs_rs_read_t read_at,
			    unsigned char *scratch, size_t scratch_length, uint64_t reference,
			    uint64_t start, uint64_t length, void *emit_context,
			    int (*emit)(void *, uint64_t, uint64_t, uint64_t, uint32_t));
extern int ntfs_rs_lookup_name(const unsigned char *data, size_t length, void *context,
			       ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length,
			       uint64_t parent_reference, const unsigned char *name, size_t name_length,
			       uint64_t *output_reference, const unsigned char *upcase);
extern int ntfs_rs_read_upcase(const unsigned char *data, size_t length, void *context,
			       ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length,
			       unsigned char *output);
extern int ntfs_rs_readdir(const unsigned char *data, size_t length, void *context,
			   ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length,
			   uint64_t parent_reference, uint64_t start, const unsigned char *resume,
			   size_t resume_length, uint32_t visibility, const unsigned char *upcase,
			   void *emit_context,
			   int (*emit)(void *, const unsigned char *, size_t, uint64_t, uint64_t, uint32_t, const unsigned char *, size_t));
extern int ntfs_rs_hidden_names(const unsigned char *data, size_t length, void *context,
    ntfs_rs_read_t read_at, unsigned char *scratch, size_t scratch_length,
    uint64_t parent_reference, uint32_t visibility, void *emit_context,
    int (*emit)(void *, const unsigned char *, size_t, uint64_t, uint64_t, uint32_t, const unsigned char *, size_t));
extern int ntfs_rs_space(const unsigned char *, void *, ntfs_rs_read_t, unsigned char *, size_t, uint64_t *);
extern size_t ntfs_rs_ea_scratch_size(void);
extern size_t ntfs_rs_lookup_scratch_size(void);
extern size_t ntfs_rs_security_scratch_size(void);
extern int ntfs_rs_read_link(const unsigned char *, void *, ntfs_rs_read_t, unsigned char *,
			     uint64_t reference, uint64_t parent, unsigned char *output, size_t output_length);
extern int ntfs_rs_get_ea(const unsigned char *, void *, ntfs_rs_read_t, unsigned char *,
			  uint64_t reference, const unsigned char *name, size_t name_length,
			  unsigned char *output, size_t output_length);
extern int ntfs_rs_list_ea(const unsigned char *, void *, ntfs_rs_read_t, unsigned char *,
			   uint64_t reference, unsigned char *output, size_t output_length);
void ntfs_rs_panic(const unsigned char *message, size_t length);
extern int ntfs_rs_validate_sidmap(const unsigned char *, size_t);
extern size_t ntfs_rs_sidmap_size(void);
extern int ntfs_rs_compile_sidmap(const unsigned char *, size_t, void *, size_t);
extern int ntfs_rs_load_security(const unsigned char *, size_t, void *, ntfs_rs_read_t,
				 unsigned char *, size_t, uint64_t);
extern int ntfs_rs_check_security(const unsigned char *, size_t, const void *, uint32_t,
				  const uint32_t *, size_t, uint32_t, uint32_t *);
extern size_t ntfs_rs_writer_size(void);
extern size_t ntfs_rs_writer_hold_capacity(void);
extern size_t ntfs_rs_journal_map_bytes(void);
extern int ntfs_rs_writer_has_usn(const void *);
extern int ntfs_rs_writer_init(void *, const unsigned char *, void *, ntfs_rs_read_t,
			       ntfs_rs_write_t, ntfs_rs_flush_t, unsigned char *, unsigned char *, uint64_t *, int);
extern size_t ntfs_rs_writer_pending(const void *);
extern int ntfs_rs_writer_drain(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t,
				ntfs_rs_flush_t, unsigned char *, int);
extern int ntfs_rs_writer_write(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				unsigned char *, uint64_t, uint64_t, const unsigned char *, size_t);
extern int ntfs_rs_writer_resize(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				 unsigned char *, uint64_t, uint64_t);
extern int ntfs_rs_writer_rename(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				 unsigned char *, uint64_t parent, uint64_t reference,
				 const unsigned char *old, size_t old_length, uint64_t new_parent,
				 const unsigned char *new, size_t new_length, int target, uint64_t other,
				 int *outcome, int linux_compatibility, const unsigned char *, size_t,
                 const void *, uint32_t, uint32_t, uint64_t, const unsigned char *, size_t);
extern int ntfs_rs_writer_finish(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				 unsigned char *);
extern int ntfs_rs_writer_create(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				 unsigned char *, uint64_t parent, const unsigned char *name,
				 size_t name_length, const unsigned char *parent_sd, size_t sd_length,
				 const void *map, uint32_t uid, uint32_t gid, uint16_t mode, uint64_t timestamp, int kind,
				 const unsigned char *target, size_t target_length,
				 const unsigned char *eas, size_t eas_length, uint64_t *result,
				 int linux_compatibility);
extern int ntfs_rs_writer_unlink(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				 unsigned char *, uint64_t parent, uint64_t reference,
				 const unsigned char *name, size_t name_length, int orphan,
				 int *outcome, int linux_compatibility);
extern int ntfs_rs_writer_reclaim(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				  unsigned char *, uint64_t reference);
extern int ntfs_rs_writer_reclaim_step(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				       unsigned char *, uint64_t reference);
extern int ntfs_rs_writer_park(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
			       unsigned char *);
extern int ntfs_rs_writer_resume_mount(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t,
    ntfs_rs_flush_t, unsigned char *);
extern uint64_t ntfs_rs_writer_activity(const void *, int *parked);
extern int ntfs_rs_writer_crowded(const void *);
extern int64_t ntfs_rs_writer_allocated_delta(const void *);
extern int ntfs_rs_writer_make_room(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t,
                                    ntfs_rs_flush_t, unsigned char *);
extern int ntfs_rs_writer_reserve(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t, unsigned char *);
extern int ntfs_rs_writer_set_ea(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				 unsigned char *, uint64_t reference, const unsigned char *name,
				 size_t name_length, const unsigned char *value, size_t value_length,
				 int remove, uint32_t flags, uint32_t mode);
extern int ntfs_rs_writer_set_times(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t,
				    ntfs_rs_flush_t, unsigned char *, uint64_t reference,
				    const uint64_t *times, uint32_t valid, uint32_t attribute_mask, uint32_t attributes);
extern int ntfs_rs_writer_set_label(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t,
				    ntfs_rs_flush_t, unsigned char *, const unsigned char *label,
				    size_t label_length);
extern size_t ntfs_rs_writer_security_scratch_size(void);
extern int ntfs_rs_writer_set_security(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t,
				       ntfs_rs_flush_t, unsigned char *, uint64_t, const unsigned char *,
				       size_t, const void *, uint32_t, const uint32_t *, size_t);
extern int ntfs_rs_writer_chown(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
				unsigned char *, uint64_t, uint32_t, uint32_t, const void *, uint32_t, const uint32_t *, size_t);
extern int ntfs_rs_writer_mode(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
			       unsigned char *, uint64_t, uint32_t);
extern int ntfs_rs_writer_link(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t,
			       unsigned char *, uint64_t, uint64_t, const unsigned char *, size_t, int);


/** @brief Return the complete mount-lifetime metadata workspace bytes. */
size_t relief_ntfs_metadata_size(void);
/** @brief Return the transaction arena bytes. */
size_t relief_ntfs_batch_size(void);
/** @brief Return the maximum accepted stream write bytes. */
size_t relief_ntfs_max_write(void);
/**
 * @brief Recover through a borrowed exclusive device before writer initialization.
 * @param fd Writable descriptor held continuously until volume close.
 * @param lease Receives an owned recovery lease, retained until writer shutdown.
 * @return Zero or negative errno, with pending recovery data retained on failure.
 */
int relief_ntfs_recovery_prepare(int fd, void **lease);
/**
 * @brief Release device and recovery-store duplicates after writer shutdown.
 * @param lease Owned recovery lease or NULL, consumed exactly once.
 */
void relief_ntfs_recovery_release(void *lease);
/** @brief Compile creation/chown mappings into aligned map storage. */
int relief_ntfs_mapping(void *map, uint32_t uid, uint32_t gid);
/** @brief Decode native descriptor owners and legacy permission bits. */
int relief_ntfs_security(const unsigned char *, size_t, uint32_t *, uint32_t *);
/** @brief Check a native descriptor with Unix-SID request credentials. */
int relief_ntfs_access(const unsigned char *, size_t, uint32_t, const uint32_t *, size_t, uint32_t);
/** @brief Resolve the complete parent reference of a directory. */
int ntfs_rs_parent(const unsigned char *, void *, ntfs_rs_read_t, unsigned char *, uint64_t, uint64_t *);
/** @brief Close USN changes and return unused preallocation on last close. */
int ntfs_rs_writer_trim(void *, void *, ntfs_rs_read_t, ntfs_rs_write_t, ntfs_rs_flush_t, unsigned char *, uint64_t, bool);

#endif
