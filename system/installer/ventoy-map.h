/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFOS_INSTALLER_VENTOY_MAP_H
#define RELIEFOS_INSTALLER_VENTOY_MAP_H

#include <stddef.h>
#include <stdint.h>

#define VENTOY_TABLE_HEADER_SIZE 36u
#define VENTOY_TABLE_MAX_SIZE (VENTOY_TABLE_HEADER_SIZE + 512u + 1024u * 1024u)
#define VENTOY_DISK_SECTOR_SIZE 512u
#define VENTOY_ISO_SECTOR_SIZE 2048u
#define VENTOY_MAX_EXTENTS 65534u

struct ventoy_extent {
    uint64_t first, count;
};

struct ventoy_map {
    uint64_t disk_bytes, image_bytes;
    uint8_t disk_guid[16], disk_signature[4];
    uint32_t count;
    struct ventoy_extent extents[];
};

/* Size in the ACPI header. Returns zero when the signature or size is invalid. */
uint32_t ventoy_table_size(const unsigned char header[VENTOY_TABLE_HEADER_SIZE]);

/* Validate and normalize an inline VTOY table. The caller frees the result. */
struct ventoy_map *ventoy_map_parse(const void *table, size_t size);

#endif
