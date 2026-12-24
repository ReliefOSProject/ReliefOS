/* SPDX-License-Identifier: Apache-2.0 */
#ifndef NETWORK_CONTROLLER_WIFI_STATUS_H
#define NETWORK_CONTROLLER_WIFI_STATUS_H
namespace nc {
enum class WifiLinkState { Unknown, Unavailable, Disconnected, Connecting, Connected };
/** @brief Read wireless association state from Linux sysfs carrier attributes.
 * @param class_net Network class directory, defaulting to the running system.
 * @return State across wireless interfaces visible under the supplied directory.
 */
WifiLinkState wifi_link_state(const char *class_net = "/sys/class/net");
}
#endif
