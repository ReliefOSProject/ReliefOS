/* SPDX-License-Identifier: Apache-2.0 */
#ifndef NETWORK_CONTROLLER_WIFI_STATUS_H
#define NETWORK_CONTROLLER_WIFI_STATUS_H
#include <string>
namespace nc {
enum class WifiLinkState { Unknown, Unavailable, Disconnected, Connecting, Connected, Wired };
constexpr int unknown_signal_dbm = -129;

/** @brief Number of active arcs for a measured RSSI, or zero without a reading. */
constexpr int signal_arcs(int dbm) {
  return dbm >= -60 ? 3 : dbm >= -72 ? 2 : dbm > unknown_signal_dbm ? 1 : 0;
}
/** @brief Read wireless association state from Linux sysfs carrier attributes.
 * @param class_net Network class directory, defaulting to the running system.
 * @param connected Optional output for the name of a connected station.
 * @return State across wireless interfaces visible under the supplied directory.
 */
WifiLinkState wifi_link_state(const char *class_net = "/sys/class/net",
                              std::string *connected = nullptr);
/** @brief Check whether the preferred default route in either IP family uses Ethernet. */
bool wired_default_route(const char *class_net = "/sys/class/net",
                         const char *route4 = "/proc/net/route",
                         const char *route6 = "/proc/net/ipv6_route");
}
#endif
