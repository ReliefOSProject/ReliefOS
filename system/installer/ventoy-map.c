/* SPDX-License-Identifier: Apache-2.0 */
#define _DEFAULT_SOURCE
#include "ventoy-map.h"
#include <endian.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define VENTOY_FS_FAT 5u

/* Ventoy's packed OS parameter block and inline image location. Unused wire
 * fields are reserved here so the parser only consumes the boot-media data. */
struct ventoy_params {
    uint8_t guid[16], checksum, disk_guid[16];
    uint64_t disk_bytes;
    uint16_t partition, filesystem;
    uint8_t image_path[384];
    uint64_t image_bytes, location_address;
    uint32_t location_bytes;
    uint8_t break_level, debug_level, chain_type, iso_format, flags[28];
    uint8_t disk_signature[4], reserved[27];
} __attribute__((packed));

struct ventoy_region {
    uint32_t sectors, first;
    uint64_t disk_first;
} __attribute__((packed));

struct ventoy_location {
    uint8_t guid[16];
    uint32_t image_sector_bytes, disk_sector_bytes, count;
    struct ventoy_region regions[];
} __attribute__((packed));

_Static_assert(sizeof(struct ventoy_params) == 512, "Ventoy parameter layout");
_Static_assert(sizeof(struct ventoy_location) == 28, "Ventoy location layout");
_Static_assert(sizeof(struct ventoy_region) == 16, "Ventoy region layout");
static const char ventoy_guid[] = "  www.ventoy.net";

static int checksum_valid(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    uint8_t sum = 0;
    for (size_t i = 0; i < size; ++i) sum += bytes[i];
    return sum == 0;
}

uint32_t ventoy_table_size(const unsigned char header[VENTOY_TABLE_HEADER_SIZE])
{
    uint32_t bytes;
    memcpy(&bytes, header + 4, sizeof(bytes));
    bytes = le32toh(bytes);
    uint32_t minimum = VENTOY_TABLE_HEADER_SIZE + sizeof(struct ventoy_params) +
                       sizeof(struct ventoy_location) + sizeof(struct ventoy_region);
    return memcmp(header, "VTOY", 4) || bytes < minimum || bytes > VENTOY_TABLE_MAX_SIZE ?
           0 : bytes;
}

struct ventoy_map *ventoy_map_parse(const void *table, size_t size)
{
    const uint8_t *bytes = table;
    errno = EINVAL;
    if (size < VENTOY_TABLE_HEADER_SIZE || ventoy_table_size(bytes) != size ||
        !checksum_valid(bytes, size)) return NULL;

    const struct ventoy_params *params = (const void *)(bytes + VENTOY_TABLE_HEADER_SIZE);
    uint64_t disk_bytes = le64toh(params->disk_bytes), image_bytes = le64toh(params->image_bytes);
    size_t location_bytes = size - VENTOY_TABLE_HEADER_SIZE - sizeof(*params);
    if (memcmp(params->guid, ventoy_guid, sizeof(params->guid)) ||
        !checksum_valid(params, sizeof(*params)) || params->location_address ||
        params->chain_type || params->iso_format ||
        le32toh(params->location_bytes) != location_bytes ||
        image_bytes < 17u * VENTOY_ISO_SECTOR_SIZE || image_bytes % VENTOY_ISO_SECTOR_SIZE ||
        disk_bytes < image_bytes || disk_bytes > INT64_MAX || disk_bytes % VENTOY_DISK_SECTOR_SIZE)
        return NULL;

    const struct ventoy_location *location = (const void *)(params + 1);
    uint32_t count = le32toh(location->count), unit = le32toh(location->image_sector_bytes);
    if (memcmp(location->guid, ventoy_guid, sizeof(location->guid)) ||
        le32toh(location->disk_sector_bytes) != VENTOY_DISK_SECTOR_SIZE ||
        (unit != VENTOY_DISK_SECTOR_SIZE && unit != VENTOY_ISO_SECTOR_SIZE) ||
        !count || count > VENTOY_MAX_EXTENTS ||
        location_bytes != sizeof(*location) + count * sizeof(*location->regions))
        return NULL;

    struct ventoy_map *map = malloc(sizeof(*map) + count * sizeof(*map->extents));
    if (!map) return NULL;
    *map = (struct ventoy_map){.disk_bytes = disk_bytes, .image_bytes = image_bytes, .count = count};
    memcpy(map->disk_guid, params->disk_guid, sizeof(map->disk_guid));
    memcpy(map->disk_signature, params->disk_signature, sizeof(map->disk_signature));
    uint64_t consumed = 0, image_sectors = image_bytes / unit;
    uint64_t disk_sectors = disk_bytes / VENTOY_DISK_SECTOR_SIZE;
    for (uint32_t i = 0; i < count; ++i) {
        const struct ventoy_region *region = &location->regions[i];
        uint64_t span = le32toh(region->sectors);
        uint64_t start = le64toh(region->disk_first);
        /* Ventoy rounds each FAT read down to 2048-byte sectors. With
         * smaller clusters this can leave a single contiguous region with
         * zero image sectors, even after Ventoy validated its disk length. */
        if (!span && count == 1 && unit == VENTOY_ISO_SECTOR_SIZE &&
            le16toh(params->filesystem) == VENTOY_FS_FAT)
            span = image_sectors;
        uint64_t sectors = span * (unit / VENTOY_DISK_SECTOR_SIZE);
        if (le32toh(region->first) != consumed || !span || span > image_sectors - consumed ||
            !start || start >= disk_sectors || sectors > disk_sectors - start) {
            free(map);
            errno = EINVAL;
            return NULL;
        }
        map->extents[i] = (struct ventoy_extent){.first = start, .count = sectors};
        consumed += span;
    }
    if (consumed == image_sectors) return map;
    free(map);
    errno = EINVAL;
    return NULL;
}
