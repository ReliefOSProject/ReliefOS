// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <sstream>

namespace rescue {
const char *text(json_object *object, const char *key)
{
    json_object *value = nullptr;
    if (!object || !json_object_object_get_ex(object, key, &value) ||
        !json_object_is_type(value, json_type_string)) return "";
    return json_object_get_string(value);
}

bool ext_filesystem(const std::string &name)
{
    return name == "ext2" || name == "ext3" || name == "ext4";
}

bool safe_scalar(const std::string &value, size_t maximum)
{
    return !value.empty() && value.size() <= maximum && value != "." && value != ".." &&
        value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-") == std::string::npos;
}

bool valid_password(const std::string &value)
{
    return !value.empty() && value.size() <= 512 && value.find_first_of("\r\n:") == std::string::npos &&
        value.find('\0') == std::string::npos;
}

bool parse_devices(const char *json, std::vector<Device> &devices)
{
    json_object *root = json_tokener_parse(json), *items = nullptr;
    if (!root) return false;
    bool valid = json_object_object_get_ex(root, "blockdevices", &items) &&
        json_object_is_type(items, json_type_array) && json_object_array_length(items) <= 4096;
    std::vector<Device> parsed;
    if (valid) for (size_t i = 0; i < json_object_array_length(items); ++i) {
        json_object *item = json_object_array_get_idx(items, i), *value = nullptr;
        if (strcmp(text(item, "type"), "part")) continue;
        Device device;
        device.path = text(item, "path");
        device.parent = text(item, "pkname");
        device.filesystem = text(item, "fstype");
        device.label = text(item, "label");
        device.uuid = text(item, "partuuid");
        device.type = text(item, "parttype");
        if (device.path.compare(0, 5, "/dev/") || device.parent.compare(0, 5, "/dev/") ||
            device.path.find_first_of("\n\r\t") != std::string::npos) { valid = false; break; }
        if (json_object_object_get_ex(item, "size", &value)) device.size = json_object_get_uint64(value);
        if (json_object_object_get_ex(item, "ro", &value)) device.readonly = json_object_get_boolean(value);
        if (json_object_object_get_ex(item, "mountpoints", &value) && json_object_is_type(value, json_type_array)) {
            for (size_t j = 0; j < json_object_array_length(value); ++j) {
                json_object *point = json_object_array_get_idx(value, j);
                if (json_object_is_type(point, json_type_string) && *json_object_get_string(point)) device.mounted = true;
            }
        }
        parsed.push_back(device);
    }
    json_object_put(root);
    if (valid) devices = std::move(parsed);
    return valid;
}

bool parse_accounts(const std::string &passwd, std::vector<std::string> &accounts)
{
    std::istringstream lines(passwd);
    std::string line;
    std::vector<std::string> parsed;
    while (std::getline(lines, line)) {
        if (line.empty()) continue;
        std::vector<std::string> fields;
        std::istringstream record(line);
        std::string field;
        while (std::getline(record, field, ':')) fields.push_back(field);
        if (line.back() == ':') fields.emplace_back();
        if (fields.size() != 7 || !safe_scalar(fields[0], 64) || fields[2].empty() ||
            fields[2].find_first_not_of("0123456789") != std::string::npos) return false;
        const std::string &shell = fields[6];
        if (fields[2].size() > 10) return false;
        unsigned long uid = strtoul(fields[2].c_str(), nullptr, 10);
        bool login = shell != "/usr/bin/nologin" && shell != "/sbin/nologin" &&
            shell != "/bin/false" && shell != "/usr/bin/false";
        if (uid == 0 || (uid >= 1000 && uid < 65534 && login)) {
            if (std::find(parsed.begin(), parsed.end(), fields[0]) != parsed.end()) return false;
            parsed.push_back(fields[0]);
        }
    }
    accounts = std::move(parsed);
    return true;
}

bool fsck_success(const std::string &filesystem, bool repair, int status)
{
    if (filesystem == "vfat") return status == 0 || (repair && status == 1);
    return status >= 0 && (status & ~3) == 0;
}
}
