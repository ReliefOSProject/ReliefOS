// SPDX-License-Identifier: Apache-2.0
#ifndef RELIEFOS_RESCUE_MODEL_H
#define RELIEFOS_RESCUE_MODEL_H
#include <json-c/json.h>
#include <string>
#include <vector>

namespace rescue {
struct Device {
    std::string path, parent, filesystem, label, uuid, type;
    unsigned long long size = 0;
    bool readonly = false, mounted = false;
};
const char *text(json_object *object, const char *key);
bool ext_filesystem(const std::string &name);
bool safe_scalar(const std::string &value, size_t maximum);
bool valid_password(const std::string &value);
bool parse_devices(const char *json, std::vector<Device> &devices);
bool parse_accounts(const std::string &passwd, std::vector<std::string> &accounts);
bool fsck_success(const std::string &filesystem, bool repair, int status);
int worker(int argc, char **argv);
}
#endif
