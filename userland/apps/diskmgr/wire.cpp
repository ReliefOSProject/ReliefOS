/* SPDX-License-Identifier: Apache-2.0 */
#include "wire.h"
#include <string.h>

namespace dm {
WireRequest encode(const Request &r)
{
    WireRequest w{};
    w.magic = RequestMagic;
    w.action = static_cast<uint32_t>(r.action);
    w.filesystem = r.filesystem;
    w.size_mib = r.size_mib;
    w.index = r.partition.info.index;
    w.sector_size = r.disk.info.sector_size;
    w.sector_count = r.disk.info.sector_count;
    w.node_device = r.disk.node_device;
    w.node_inode = r.disk.node_inode;
    w.device_number = r.disk.device_number;
    w.sequence = r.disk.sequence;
    w.first_lba = r.partition.info.first_lba;
    w.partition_sectors = r.partition.info.sector_count;
    memcpy(w.header, r.disk.header, sizeof(w.header));
    memcpy(w.disk, r.disk.info.path, sizeof(w.disk));
    memcpy(w.partition, r.partition.info.path, sizeof(w.partition));
    memcpy(w.uuid, r.partition.uuid, sizeof(w.uuid));
    memcpy(w.label, r.label, sizeof(w.label));
    return w;
}

template <size_t N>
static bool device_path(const char (&text)[N], bool optional)
{
    if (!memchr(text, 0, N)) return false;
    if (!text[0]) return optional;
    if (strncmp(text, "/dev/", 5) || !text[5]) return false;
    const char *name = text + 5;
    return strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789") == strlen(name);
}

bool decode(const WireRequest &w, bool inspect, Request &r)
{
    if (w.magic != RequestMagic || w.action > static_cast<uint32_t>(Action::Unmount))
        return false;
    Action action = static_cast<Action>(w.action);
    if (inspect != (action == Action::Refresh) || !device_path(w.disk, inspect)) return false;
    r = Request{};
    r.action = action;
    memcpy(r.disk.info.path, w.disk, sizeof(w.disk));
    if (inspect) return true;
    if (!memchr(w.label, 0, sizeof(w.label)) ||
        ((action == Action::Create || action == Action::Format) && !valid_filesystem(w.filesystem)) ||
        (action == Action::Create && !w.size_mib))
        return false;
    if (action != Action::Create) {
        if (!device_path(w.partition, false) || !memchr(w.uuid, 0, sizeof(w.uuid)) || !w.uuid[0])
            return false;
        memcpy(r.partition.info.path, w.partition, sizeof(w.partition));
        memcpy(r.partition.uuid, w.uuid, sizeof(w.uuid));
        r.partition.info.index = w.index;
        r.partition.info.first_lba = w.first_lba;
        r.partition.info.sector_count = w.partition_sectors;
    }
    r.disk.info.sector_size = w.sector_size;
    r.disk.info.sector_count = w.sector_count;
    r.disk.node_device = w.node_device;
    r.disk.node_inode = w.node_inode;
    r.disk.device_number = w.device_number;
    r.disk.sequence = w.sequence;
    r.disk.identity_valid = true;
    memcpy(r.disk.header, w.header, sizeof(w.header));
    memcpy(r.label, w.label, sizeof(w.label));
    r.filesystem = w.filesystem;
    r.size_mib = w.size_mib;
    return true;
}
}
