/* SPDX-License-Identifier: Apache-2.0 */
#ifndef NETWORK_CONTROLLER_WIFI_H
#define NETWORK_CONTROLLER_WIFI_H
#include "session.h"
#include <sys/types.h>
namespace nc {
struct WifiAnchor {
  int x, y, width, height;
};
/** @brief Open the FLTK wireless selector using an authenticated worker.
 * @param session Ready worker, borrowed for the window lifetime.
 * @return FLTK event-loop result.
 */
int wifi_window(Session &session, const WifiAnchor *anchor = nullptr, bool observe_only = false);
/** @brief Launch the installed selector, authenticating when it opens.
 * @return Child PID, or -1 with errno on fork failure.
 */
pid_t open_wifi_selector(const WifiAnchor *anchor = nullptr);
/** @brief Run an unprivileged, single-instance XEmbed wireless tray entry.
 * @return Zero on shutdown, one on an X11 initialization error.
 */
int wifi_tray();
}
#endif
