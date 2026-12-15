/* SPDX-License-Identifier: Apache-2.0 */
#include "ventoy-map.h"
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum {
    PARAMS = 36,
    LOCATION = PARAMS + 512,
    FIRST_REGION = LOCATION + 28,
    SECOND_REGION = FIRST_REGION + 16,
    TABLE_SIZE = SECOND_REGION + 16
};

static void store_le(unsigned char *out, unsigned length, uint64_t value)
{
    for (unsigned i = 0; i < length; ++i) out[i] = value >> (i * 8);
}

static void seal(unsigned char *data, size_t length, size_t checksum)
{
    data[checksum] = 0;
    for (size_t i = 0; i < length; ++i)
        if (i != checksum) data[checksum] -= data[i];
}

static void valid_table(unsigned char table[TABLE_SIZE], uint32_t image_sector_bytes)
{
    static const char guid[] = "  www.ventoy.net";
    uint32_t scale = 2048 / image_sector_bytes;
    memset(table, 0, TABLE_SIZE);
    memcpy(table, "VTOY", 4);
    store_le(table + 4, 4, TABLE_SIZE);
    memcpy(table + PARAMS, guid, sizeof(guid) - 1);
    store_le(table + PARAMS + 33, 8, 512 * 512);
    store_le(table + PARAMS + 429, 8, 20 * 2048);
    store_le(table + PARAMS + 445, 4, TABLE_SIZE - LOCATION);
    memcpy(table + LOCATION, guid, sizeof(guid) - 1);
    store_le(table + LOCATION + 16, 4, image_sector_bytes);
    store_le(table + LOCATION + 20, 4, 512);
    store_le(table + LOCATION + 24, 4, 2);
    store_le(table + FIRST_REGION, 4, 17 * scale);
    store_le(table + FIRST_REGION + 8, 8, 200);
    store_le(table + SECOND_REGION, 4, 3 * scale);
    store_le(table + SECOND_REGION + 4, 4, 17 * scale);
    store_le(table + SECOND_REGION + 8, 8, 100);
    seal(table + PARAMS, 512, 16);
    seal(table, TABLE_SIZE, 9);
}

static void contiguous_fat(void)
{
    /* Ventoy Normal Mode on a FAT32 volume with 512-byte clusters. */
    unsigned char table[TABLE_SIZE];
    const size_t length = SECOND_REGION;
    const uint64_t image_bytes = 38381568, disk_first = 5075;
    valid_table(table, 2048);
    store_le(table + 4, 4, length);
    store_le(table + PARAMS + 33, 8, 134217728);
    store_le(table + PARAMS + 43, 2, 5);
    store_le(table + PARAMS + 429, 8, image_bytes);
    store_le(table + PARAMS + 445, 4, length - LOCATION);
    store_le(table + LOCATION + 24, 4, 1);
    store_le(table + FIRST_REGION, 4, 0);
    store_le(table + FIRST_REGION + 8, 8, disk_first);
    seal(table + PARAMS, 512, 16);
    seal(table, length, 9);
    struct ventoy_map *map = ventoy_map_parse(table, length);
    assert(map && map->count == 1 && map->image_bytes == image_bytes);
    assert(map->extents[0].first == disk_first && map->extents[0].count == image_bytes / 512);
    free(map);

    store_le(table + FIRST_REGION + 8, 8, 134217728 / 512 - 2);
    seal(table, length, 9);
    assert(!ventoy_map_parse(table, length) && errno == EINVAL);

    store_le(table + FIRST_REGION + 8, 8, disk_first);
    store_le(table + PARAMS + 43, 2, 0); /* exFAT */
    seal(table + PARAMS, 512, 16);
    seal(table, length, 9);
    assert(!ventoy_map_parse(table, length) && errno == EINVAL);

    valid_table(table, 2048);
    store_le(table + PARAMS + 43, 2, 5);
    store_le(table + FIRST_REGION, 4, 0);
    seal(table + PARAMS, 512, 16);
    seal(table, TABLE_SIZE, 9);
    assert(!ventoy_map_parse(table, TABLE_SIZE) && errno == EINVAL);
}

int main(void)
{
    contiguous_fat();
    unsigned char table[TABLE_SIZE];
    for (uint32_t unit = 512; unit <= 2048; unit *= 4) {
        valid_table(table, unit);
        struct ventoy_map *map = ventoy_map_parse(table, sizeof(table));
        assert(map && map->count == 2 && map->image_bytes == 20 * 2048);
        assert(map->extents[0].first == 200 && map->extents[0].count == 68);
        assert(map->extents[1].first == 100 && map->extents[1].count == 12);
        free(map);
    }

    assert(!ventoy_map_parse(table, sizeof(table) - 1) && errno == EINVAL);
    ++table[9];
    assert(!ventoy_map_parse(table, sizeof(table)) && errno == EINVAL);
    ++table[PARAMS + 16];
    seal(table, sizeof(table), 9);
    assert(!ventoy_map_parse(table, sizeof(table)) && errno == EINVAL);

    valid_table(table, 2048);
    ++table[SECOND_REGION + 4];
    seal(table, sizeof(table), 9);
    assert(!ventoy_map_parse(table, sizeof(table)) && errno == EINVAL);

    valid_table(table, 2048);
    store_le(table + SECOND_REGION + 8, 8, 501);
    seal(table, sizeof(table), 9);
    assert(!ventoy_map_parse(table, sizeof(table)) && errno == EINVAL);

    valid_table(table, 2048);
    --table[SECOND_REGION];
    seal(table, sizeof(table), 9);
    assert(!ventoy_map_parse(table, sizeof(table)) && errno == EINVAL);
    return 0;
}
