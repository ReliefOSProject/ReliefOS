/* SPDX-License-Identifier: Apache-2.0 */
#include "wifi_status.h"
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <net/if.h>
#include <net/route.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace nc {
namespace {
bool is_wireless(const char *path, bool &wireless) {
  FILE *file = fopen(path, "r");
  if (!file) return false;
  char line[128];
  bool valid = true;
  wireless = false;
  while (fgets(line, sizeof(line), file))
    if (!strcmp(line, "DEVTYPE=wlan\n") || !strcmp(line, "DEVTYPE=wlan")) wireless = true;
  if (ferror(file)) valid = false;
  if (fclose(file) != 0) valid = false;
  return valid;
}
bool read_operstate(const char *path, WifiLinkState &state) {
  FILE *file = fopen(path, "r");
  if (!file) return false;
  char value[32];
  bool valid = fgets(value, sizeof(value), file) != nullptr;
  if (valid) {
    size_t length = strlen(value);
    if (length && value[length - 1] == '\n') value[--length] = 0;
    int next;
    while ((next = fgetc(file)) != EOF)
      if (!isspace(static_cast<unsigned char>(next))) valid = false;
  }
  bool io_error = ferror(file) != 0;
  if (fclose(file) != 0) io_error = true;
  if (!valid || io_error) return false;
  if (!strcmp(value, "up")) state = WifiLinkState::Connected;
  else if (!strcmp(value, "dormant")) state = WifiLinkState::Connecting;
  else if (!strcmp(value, "down") || !strcmp(value, "lowerlayerdown")) state = WifiLinkState::Disconnected;
  else return false;
  return true;
}

bool default_interface(const char *path, bool ipv6, char (&name)[16]) {
  FILE *file = fopen(path, "r");
  if (!file) return false;
  unsigned best = UINT_MAX;
  bool found = false;
  char line[512];
  while (fgets(line, sizeof(line), file)) {
    unsigned flags, metric, destination, mask;
    char iface[16], prefix[33];
    if (ipv6) {
      if (sscanf(line, "%32[0-9a-fA-F] %x %*32s %x %*32s %x %*x %*x %x %15s",
                 prefix, &destination, &mask, &metric, &flags, iface) != 6 ||
          strcmp(prefix, "00000000000000000000000000000000")) continue;
    } else if (sscanf(line, "%15s %x %*x %x %*u %*u %u %x",
                      iface, &destination, &flags, &metric, &mask) != 5) continue;
    if (destination || mask || !(flags & RTF_UP) || (flags & RTF_REJECT) ||
        (found && metric >= best)) continue;
    best = metric;
    strcpy(name, iface);
    found = true;
  }
  fclose(file);
  return found;
}

bool wired(const char *class_net, const char *name) {
  if (!strcmp(name, "lo") || !strcmp(name, ".") || !strcmp(name, "..") || strchr(name, '/'))
    return false;
  std::string path = std::string(class_net) + "/" + name;
  bool wireless;
  WifiLinkState state;
  if (!is_wireless((path + "/uevent").c_str(), wireless) || wireless ||
      !read_operstate((path + "/operstate").c_str(), state) ||
      state != WifiLinkState::Connected) return false;
  // ReliefNT currently exposes some Ethernet devices without a physical sysfs parent.
  if (!strncmp(name, "eth", 3) && name[3] &&
      name[3 + strspn(name + 3, "0123456789")] == '\0') return true;
  if (access((path + "/device").c_str(), F_OK)) return false;
  FILE *type = fopen((path + "/type").c_str(), "r");
  if (!type) return false;
  unsigned value;
  bool ethernet = fscanf(type, "%u", &value) == 1 && value == 1; // ARPHRD_ETHER
  fclose(type);
  return ethernet;
}
}

bool wired_default_route(const char *class_net, const char *route4, const char *route6) {
  char name[16];
  return (default_interface(route4, false, name) && wired(class_net, name)) ||
         (default_interface(route6, true, name) && wired(class_net, name));
}

WifiLinkState wifi_link_state(const char *class_net, std::string *connected) {
  if (connected) connected->clear();
  if (!class_net || !*class_net) return WifiLinkState::Unknown;
  DIR *directory = opendir(class_net);
  if (!directory) return WifiLinkState::Unknown;
  bool found_wireless = false;
  bool unavailable_state = false;
  WifiLinkState result = WifiLinkState::Disconnected;
  while (dirent *entry = readdir(directory)) {
    if (entry->d_name[0] == '.' &&
        (!entry->d_name[1] || (entry->d_name[1] == '.' && !entry->d_name[2]))) continue;
    char uevent[512], operstate[512];
    int uevent_length = snprintf(uevent, sizeof(uevent), "%s/%s/uevent", class_net, entry->d_name);
    int operstate_length = snprintf(operstate, sizeof(operstate), "%s/%s/operstate", class_net, entry->d_name);
    if (uevent_length < 0 || static_cast<size_t>(uevent_length) >= sizeof(uevent) ||
        operstate_length < 0 || static_cast<size_t>(operstate_length) >= sizeof(operstate)) {
      unavailable_state = true;
      continue;
    }
    bool wireless = false;
    if (!is_wireless(uevent, wireless)) {
      unavailable_state = true;
      continue;
    }
    if (!wireless) continue;
    found_wireless = true;
    WifiLinkState current = WifiLinkState::Unknown;
    if (!read_operstate(operstate, current)) unavailable_state = true;
    else if (current == WifiLinkState::Connected) {
      result = current;
      if (connected) *connected = entry->d_name;
      break;
    } else if (current == WifiLinkState::Connecting) result = current;
  }
  closedir(directory);
  if (result == WifiLinkState::Connected) return result;
  if (!found_wireless) return WifiLinkState::Unavailable;
  if (result == WifiLinkState::Connecting) return result;
  return unavailable_state ? WifiLinkState::Unknown : WifiLinkState::Disconnected;
}
}
