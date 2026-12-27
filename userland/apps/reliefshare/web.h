// SPDX-License-Identifier: Apache-2.0
#ifndef RELIEFOS_RELIEFSHARE_WEB_H
#define RELIEFOS_RELIEFSHARE_WEB_H

#include <cstddef>
#include <string>

namespace reliefshare {
struct Asset {
    const char *body;
    size_t size;
    const char *type;
};
Asset web_asset(const std::string &path);
}
#endif
