/* SPDX-License-Identifier: Apache-2.0 */
#ifndef NETWORK_CONTROLLER_WIRELESS_H
#define NETWORK_CONTROLLER_WIRELESS_H
#include "model.h"
namespace nc {
/** @brief Query nl80211 station identity without modifying it.
 * @param name Validated interface name. @return True for a managed Wi-Fi station.
 */
bool wireless_interface(const char *name);
/** @brief Read the associated station's RSSI over nl80211.
 * @param name Interface name. @return Signed dBm, or unknown_signal_dbm.
 */
int wireless_signal(const char *name);
/** @brief Execute a validated Wi-Fi worker request in a cancellable child process.
 * @param request Operation with binary-safe SSID and exact BSS identity.
 * @return Zero after the real completion, or nonzero with diagnostics on stdout.
 */
int wireless_run(const Request &request);
}
#endif
