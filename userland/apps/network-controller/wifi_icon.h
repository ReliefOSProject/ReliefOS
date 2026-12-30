/* SPDX-License-Identifier: Apache-2.0 */
#ifndef NETWORK_CONTROLLER_WIFI_ICON_H
#define NETWORK_CONTROLLER_WIFI_ICON_H
#include "wifi_status.h"
#include <X11/Xlib.h>
namespace nc {
/** @brief Paint one state-aware wireless icon in a tray window. */
void draw_wifi_icon(Display *display, Window window, WifiLinkState state, int signal_dbm);
}
#endif
