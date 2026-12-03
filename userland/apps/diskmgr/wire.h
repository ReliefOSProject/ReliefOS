/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFOS_DISKMGR_WIRE_H
#define RELIEFOS_DISKMGR_WIRE_H

#include "model.h"

namespace dm {
constexpr uint32_t RequestMagic = 0x444d5131U;
constexpr uint32_t ReplyMagic = 0x444d5231U;

/* Only integral and byte-array fields cross the privilege boundary. In
 * particular, never copy untrusted bytes into the bools in a Request. */
struct WireRequest {
    uint32_t magic, action, filesystem, size_mib, index, sector_size;
    uint64_t sector_count, node_device, node_inode, device_number, sequence;
    uint64_t first_lba, partition_sectors;
    uint8_t header[512];
    char disk[RELIEFOS_BLOCK_PATH_LEN], partition[RELIEFOS_BLOCK_PATH_LEN];
    char uuid[37], label[RELIEFOS_BLOCK_NAME_LEN];
};
static_assert(sizeof(WireRequest) <= 4096, "request must fit atomically in a Linux pipe");

WireRequest encode(const Request &request);
bool decode(const WireRequest &wire, bool inspect, Request &request);
}
#endif
