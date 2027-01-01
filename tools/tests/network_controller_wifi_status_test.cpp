/* SPDX-License-Identifier: Apache-2.0 */
#include "wifi_status.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
void interface(const char *root, const char *name, bool wireless, const char *operstate) {
  char path[512];
  int length = snprintf(path, sizeof(path), "%s/%s", root, name);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(mkdir(path, 0755) == 0);
  length = snprintf(path, sizeof(path), "%s/%s/uevent", root, name);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  FILE *event = fopen(path, "w");
  assert(event && fprintf(event, "INTERFACE=%s\nIFINDEX=2\n%s", name,
                          wireless ? "DEVTYPE=wlan\n" : "") > 0 && fclose(event) == 0);
  if (operstate) {
    length = snprintf(path, sizeof(path), "%s/%s/operstate", root, name);
    assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
    FILE *file = fopen(path, "w");
    assert(file);
    assert(fputs(operstate, file) >= 0);
    assert(fclose(file) == 0);
  }
}
}

int main() {
  char root[] = "/tmp/network-controller-wifi-status-XXXXXX";
  assert(mkdtemp(root));
  assert(nc::wifi_link_state(root) == nc::WifiLinkState::Unavailable);
  interface(root, "eth0", false, "up\n");
  assert(nc::wifi_link_state(root) == nc::WifiLinkState::Unavailable);
  interface(root, "wlan0", true, "down\n");
  assert(nc::wifi_link_state(root) == nc::WifiLinkState::Disconnected);
  std::string routes = std::string(root) + "/routes";
  FILE *route_file = fopen(routes.c_str(), "w");
  assert(route_file && fputs("eth0 00000000 0100A8C0 0003 0 0 100 00000000\n"
                             "wlan0 00000000 0100A8C0 0003 0 0 600 00000000\n", route_file) >= 0);
  assert(fclose(route_file) == 0);
  assert(nc::wired_default_route(root, routes.c_str(), "/dev/null"));
  route_file = fopen(routes.c_str(), "w");
  assert(route_file && fputs("wlan0 00000000 0100A8C0 0003 0 0 100 00000000\n"
                             "eth0 00000000 0100A8C0 0003 0 0 600 00000000\n", route_file) >= 0);
  assert(fclose(route_file) == 0);
  assert(!nc::wired_default_route(root, routes.c_str(), "/dev/null"));
  route_file = fopen(routes.c_str(), "w");
  assert(route_file && fputs("00000000000000000000000000000000 00 "
                             "00000000000000000000000000000000 00 "
                             "fe800000000000000000000000000001 00000064 00000000 00000000 00000003 eth0\n", route_file) >= 0);
  assert(fclose(route_file) == 0);
  assert(nc::wired_default_route(root, "/dev/null", routes.c_str()));
  assert(unlink(routes.c_str()) == 0);
  interface(root, "wlan1", true, "up\n");
  std::string connected;
  assert(nc::wifi_link_state(root) == nc::WifiLinkState::Connected);
  assert(nc::wifi_link_state(root, &connected) == nc::WifiLinkState::Connected && connected == "wlan1");
  assert(nc::signal_arcs(-80) == 1 && nc::signal_arcs(-65) == 2 && nc::signal_arcs(-60) == 3);
  assert(nc::signal_arcs(nc::unknown_signal_dbm) == 0);
  char path[512];
  int length = snprintf(path, sizeof(path), "%s/wlan1/operstate", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  FILE *file = fopen(path, "w");
  assert(file && fputs("dormant\n", file) >= 0 && fclose(file) == 0);
  assert(nc::wifi_link_state(root, &connected) == nc::WifiLinkState::Connecting && connected.empty());
  file = fopen(path, "w");
  assert(file && fputs("up\n", file) >= 0 && fclose(file) == 0);
  assert(unlink(path) == 0);
  assert(nc::wifi_link_state(root) == nc::WifiLinkState::Unknown);
  length = snprintf(path, sizeof(path), "%s/wlan0/operstate", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  file = fopen(path, "w");
  assert(file && fputs("yes\n", file) >= 0 && fclose(file) == 0);
  assert(nc::wifi_link_state(root) == nc::WifiLinkState::Unknown);
  length = snprintf(path, sizeof(path), "%s/eth0/operstate", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(unlink(path) == 0);
  length = snprintf(path, sizeof(path), "%s/eth0", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  length = snprintf(path, sizeof(path), "%s/eth0/uevent", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(unlink(path) == 0);
  length = snprintf(path, sizeof(path), "%s/eth0", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(rmdir(path) == 0);
  length = snprintf(path, sizeof(path), "%s/wlan1", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  length = snprintf(path, sizeof(path), "%s/wlan1/uevent", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(unlink(path) == 0);
  length = snprintf(path, sizeof(path), "%s/wlan1", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(rmdir(path) == 0);
  length = snprintf(path, sizeof(path), "%s/wlan0/uevent", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(unlink(path) == 0);
  length = snprintf(path, sizeof(path), "%s/wlan0/operstate", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(unlink(path) == 0);
  length = snprintf(path, sizeof(path), "%s/wlan0", root);
  assert(length > 0 && static_cast<size_t>(length) < sizeof(path));
  assert(rmdir(path) == 0);
  assert(rmdir(root) == 0);
  puts("PASS Wi-Fi tray link-state discovery, operstate parsing, and unknown-state handling");
}
