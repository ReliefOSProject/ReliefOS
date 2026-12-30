// SPDX-License-Identifier: Apache-2.0
#include "web.h"

namespace reliefshare {
namespace {
#include "web_assets.inc"

}

Asset web_asset(const std::string &path)
{
    if (path == "/") return {Html, sizeof(Html) - 1, "text/html; charset=utf-8"};
    if (path == "/app.css") return {Css, sizeof(Css) - 1, "text/css; charset=utf-8"};
    if (path == "/app.js") return {Javascript, sizeof(Javascript) - 1, "text/javascript; charset=utf-8"};
    return {nullptr, 0, nullptr};
}
}
