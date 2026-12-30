/* SPDX-License-Identifier: Apache-2.0 */
#include "wireless.h"
#include "supplicant.h"
#include "wifi_status.h"
#include <errno.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

namespace nc {
namespace {
/** @brief Read the monotonic operation clock. @return Milliseconds or zero. */
uint64_t milliseconds() {
  struct timespec value{};
  clock_gettime(CLOCK_MONOTONIC, &value);
  return uint64_t(value.tv_sec) * 1000 + value.tv_nsec / 1000000;
}
/** @brief Borrow an attribute from checked aligned bytes.
 * @param data Payload. @param size Length. @param type Attribute ID.
 * @return Attribute or null for missing or malformed input.
 */
const nlattr *attribute(const void *data, size_t size, unsigned type) {
  auto *cursor = static_cast<const char *>(data);
  while (size >= NLA_HDRLEN) {
    const auto *entry = reinterpret_cast<const nlattr *>(cursor);
    if (entry->nla_len < NLA_HDRLEN || size_t(NLA_ALIGN(entry->nla_len)) > size) return nullptr;
    if ((entry->nla_type & NLA_TYPE_MASK) == type) return entry;
    size -= NLA_ALIGN(entry->nla_len);
    cursor += NLA_ALIGN(entry->nla_len);
  }
  return nullptr;
}
/** @brief Borrow one nested attribute. @param parent Container. @param type ID. @return Attribute or null. */
const nlattr *nested(const nlattr *parent, unsigned type) {
  return parent ? attribute(reinterpret_cast<const char *>(parent) + NLA_HDRLEN,
                            parent->nla_len - NLA_HDRLEN, type) : nullptr;
}
/** @brief Copy an unaligned native scalar. @param entry Attribute. @param out Value. @return Valid width. */
template <class T> bool scalar(const nlattr *entry, T &out) {
  if (!entry || entry->nla_len != NLA_HDRLEN + sizeof(out)) return false;
  memcpy(&out, reinterpret_cast<const char *>(entry) + NLA_HDRLEN, sizeof(out));
  return true;
}
/** @brief A bounded native Linux generic-netlink request. */
struct Query {
  nlmsghdr header{};
  genlmsghdr generic{};
  char attributes[512]{};
  /** @brief Initialize a command. @param family ID. @param command ID. @param flags Request flags. @param seq Sequence. */
  Query(unsigned family, unsigned command, unsigned flags, unsigned seq) {
    header.nlmsg_len = NLMSG_HDRLEN + GENL_HDRLEN;
    header.nlmsg_type = family;
    header.nlmsg_flags = NLM_F_REQUEST | flags;
    header.nlmsg_seq = seq;
    generic.cmd = command;
    generic.version = 1;
  }
  /** @brief Append a bounded attribute. @param type ID. @param data Bytes. @param size Length. @return Fits. */
  bool add(unsigned type, const void *data, size_t size) {
    size_t at = NLMSG_ALIGN(header.nlmsg_len), length = NLA_ALIGN(NLA_HDRLEN + size);
    if (size > sizeof(attributes) || at + length > sizeof(*this)) return false;
    auto *entry = reinterpret_cast<nlattr *>(reinterpret_cast<char *>(this) + at);
    entry->nla_len = NLA_HDRLEN + size;
    entry->nla_type = type;
    if (size) memcpy(reinterpret_cast<char *>(entry) + NLA_HDRLEN, data, size);
    header.nlmsg_len = at + length;
    return true;
  }
};

/** @brief Isolated control and event sockets, owned by one worker child. */
class Radio {
  int control_ = -1, events_ = -1;
  unsigned sequence_ = 0;
  uint16_t family_ = 0;
  uint32_t index_ = 0, scan_group_ = 0, mlme_group_ = 0;
  unsigned timeout_;

  /** @brief Bind an independent kernel netlink endpoint. @return Descriptor or -1. */
  int socket_open() {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
    sockaddr_nl local{};
    local.nl_family = AF_NETLINK;
    if (fd >= 0 && bind(fd, reinterpret_cast<sockaddr *>(&local), sizeof(local))) {
      int saved = errno;
      close(fd);
      errno = saved;
      return -1;
    }
    return fd;
  }
  /** @brief Receive a kernel datagram before a deadline.
   * @param fd Endpoint. @param buffer Storage. @param size Capacity. @param deadline Monotonic limit.
   * @return Bytes or -1 with errno, including truncation and event loss.
   */
  int receive(int fd, void *buffer, size_t size, uint64_t deadline) {
    for (;;) {
      uint64_t now = milliseconds();
      if (now >= deadline) { errno = ETIMEDOUT; return -1; }
      pollfd state{fd, POLLIN, 0};
      int ready = poll(&state, 1, deadline - now);
      if (ready < 0 && errno == EINTR) continue;
      if (ready <= 0) { if (!ready) errno = ETIMEDOUT; return -1; }
      sockaddr_nl sender{};
      socklen_t length = sizeof(sender);
      ssize_t count = recvfrom(fd, buffer, size, MSG_TRUNC,
                               reinterpret_cast<sockaddr *>(&sender), &length);
      if (count < 0 && errno == EINTR) continue;
      if (count < 0) return -1;
      if (count > ssize_t(size) || count < NLMSG_HDRLEN || sender.nl_pid) {
        errno = EPROTO;
        return -1;
      }
      return count;
    }
  }
  /** @brief Parse a discovered BSS while preserving its binary SSID.
   * @param data Attributes. @param size Length. @param rows Output table. @return Well-formed record.
   */
  bool bss(const void *data, size_t size, Array<WirelessBss> &rows) {
    const nlattr *container = attribute(data, size, NL80211_ATTR_BSS);
    const nlattr *mac = nested(container, NL80211_BSS_BSSID);
    WirelessBss row;
    uint32_t status = 0, frequency;
    uint16_t capability;
    int32_t signal;
    if (!mac || mac->nla_len != NLA_HDRLEN + 6 ||
        !scalar(nested(container, NL80211_BSS_FREQUENCY), frequency) ||
        !scalar(nested(container, NL80211_BSS_CAPABILITY), capability)) return false;
    if (!scalar(nested(container, NL80211_BSS_SIGNAL_MBM), signal)) signal = -10000;
    scalar(nested(container, NL80211_BSS_STATUS), status);
    const auto *address = reinterpret_cast<const unsigned char *>(mac) + NLA_HDRLEN;
    char text[65];
    snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x",
             address[0], address[1], address[2], address[3], address[4], address[5]);
    if (!row.bssid.set(text)) return false;
    const nlattr *ies = nested(container, NL80211_BSS_INFORMATION_ELEMENTS);
    const unsigned char *ssid = nullptr;
    unsigned ssid_length = 0;
    if (ies) {
      const auto *cursor = reinterpret_cast<const unsigned char *>(ies) + NLA_HDRLEN;
      size_t left = ies->nla_len - NLA_HDRLEN;
      while (left >= 2) {
        unsigned length = cursor[1];
        if (length + 2 > left) return false;
        if (!cursor[0]) { if (length > 32) return false; ssid = cursor + 2; ssid_length = length; }
        /* RSN and vendor WPA imply protection even with an inconsistent privacy bit. */
        if (cursor[0] == 48 || (cursor[0] == 221 && length >= 4 &&
            !memcmp(cursor + 2, "\x00\x50\xf2\x01", 4))) capability |= 0x10;
        cursor += length + 2;
        left -= length + 2;
      }
      if (left) return false;
    }
    for (unsigned n = 0; n < ssid_length; ++n) snprintf(text + 2*n, 3, "%02x", ssid[n]);
    if (!ssid_length) strcpy(text, "-");
    if (!row.ssid_hex.set(text)) return false;
    row.security = wireless_security(ies ? reinterpret_cast<const unsigned char *>(ies) + NLA_HDRLEN : nullptr,
                                     ies ? ies->nla_len - NLA_HDRLEN : 0, capability);
    row.frequency = frequency;
    row.capability = capability;
    row.signal_mbm = signal;
    row.associated = status == NL80211_BSS_STATUS_ASSOCIATED;
    return rows.size() < 256 && rows.push(row);
  }
  /** @brief Parse family identity and its named multicast groups.
   * @param data Attributes. @param size Length. @return Valid family description.
   */
  bool family(const void *data, size_t size) {
    if (!scalar(attribute(data, size, CTRL_ATTR_FAMILY_ID), family_)) return false;
    const nlattr *groups = attribute(data, size, CTRL_ATTR_MCAST_GROUPS);
    if (!groups) return true;
    const char *cursor = reinterpret_cast<const char *>(groups) + NLA_HDRLEN;
    size_t left = groups->nla_len - NLA_HDRLEN;
    while (left >= NLA_HDRLEN) {
      const auto *group = reinterpret_cast<const nlattr *>(cursor);
      if (group->nla_len < NLA_HDRLEN || size_t(NLA_ALIGN(group->nla_len)) > left) return false;
      const nlattr *name = nested(group, CTRL_ATTR_MCAST_GRP_NAME);
      uint32_t id;
      if (name && scalar(nested(group, CTRL_ATTR_MCAST_GRP_ID), id)) {
        const char *label = reinterpret_cast<const char *>(name) + NLA_HDRLEN;
        if (name->nla_len == NLA_HDRLEN + 5 && !memcmp(label, "scan", 5)) scan_group_ = id;
        if (name->nla_len == NLA_HDRLEN + 5 && !memcmp(label, "mlme", 5)) mlme_group_ = id;
      }
      left -= NLA_ALIGN(group->nla_len);
      cursor += NLA_ALIGN(group->nla_len);
    }
    return !left;
  }
  /** @brief Send one query and consume its complete reply and ACK.
   * @param query Bounded request. @param rows Optional scan output.
   * @return Success, preserving kernel errno on failure.
   */
  bool exchange(const Query &query, Array<WirelessBss> *rows = nullptr,
                int *signal = nullptr) {
    sockaddr_nl kernel{};
    kernel.nl_family = AF_NETLINK;
    if (sendto(control_, &query, query.header.nlmsg_len, 0,
        reinterpret_cast<sockaddr *>(&kernel), sizeof(kernel)) != ssize_t(query.header.nlmsg_len)) return false;
    bool dump = (query.header.nlmsg_flags & NLM_F_DUMP) == NLM_F_DUMP;
    bool needs_data = query.header.nlmsg_type == GENL_ID_CTRL || query.generic.cmd == NL80211_CMD_GET_INTERFACE;
    bool received_data = false, received_ack = false;
    uint64_t deadline = milliseconds() + timeout_;
    for (;;) {
      alignas(8) char buffer[16384];
      int received = receive(control_, buffer, sizeof(buffer), deadline);
      if (received < 0) return false;
      unsigned left = static_cast<unsigned>(received);
      for (auto *header = reinterpret_cast<nlmsghdr *>(buffer); NLMSG_OK(header, left);
           header = NLMSG_NEXT(header, left)) {
        if (header->nlmsg_seq != query.header.nlmsg_seq) continue;
        if (header->nlmsg_flags & NLM_F_DUMP_INTR) { errno = EINTR; return false; }
        if (header->nlmsg_type == NLMSG_ERROR) {
          if (header->nlmsg_len < NLMSG_LENGTH(sizeof(nlmsgerr))) { errno = EPROTO; return false; }
          int error = reinterpret_cast<nlmsgerr *>(NLMSG_DATA(header))->error;
          if (error) { errno = -error; return false; }
          received_ack = true;
          if (!dump && (!needs_data || received_data)) return true;
          continue;
        }
        if (header->nlmsg_type == NLMSG_DONE) {
          if (!dump) { errno = EPROTO; return false; }
          int error = 0;
          if (header->nlmsg_len >= NLMSG_LENGTH(sizeof(error))) memcpy(&error, NLMSG_DATA(header), sizeof(error));
          if (error) { errno = error < 0 ? -error : error; return false; }
          return true;
        }
        if (header->nlmsg_type != query.header.nlmsg_type || header->nlmsg_len < NLMSG_HDRLEN + GENL_HDRLEN) {
          errno = EPROTO; return false;
        }
        const char *data = reinterpret_cast<const char *>(header) + NLMSG_HDRLEN + GENL_HDRLEN;
        size_t length = header->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
        bool valid = true;
        if (query.header.nlmsg_type == GENL_ID_CTRL) valid = family(data, length);
        else if (query.generic.cmd == NL80211_CMD_GET_INTERFACE) {
          uint32_t type = 0;
          valid = scalar(attribute(data, length, NL80211_ATTR_IFTYPE), type) && type == NL80211_IFTYPE_STATION;
        } else if (rows) valid = bss(data, length, *rows);
        else if (signal &&
                 reinterpret_cast<const genlmsghdr *>(NLMSG_DATA(header))->cmd == NL80211_CMD_NEW_STATION) {
          int8_t dbm;
          if (scalar(nested(attribute(data, length, NL80211_ATTR_STA_INFO),
                            NL80211_STA_INFO_SIGNAL), dbm) && dbm > *signal)
            *signal = dbm;
        }
        if (!valid) { errno = EPROTO; return false; }
        received_data = true;
        if (!dump && received_ack) return true;
      }
      if (left) { errno = EPROTO; return false; }
    }
  }
public:
  explicit Radio(unsigned timeout = 3000) : timeout_(timeout) {}

  /** @brief Close both worker-owned sockets. */
  ~Radio() { if (control_ >= 0) close(control_); if (events_ >= 0) close(events_); }
  /** @brief Discover the family and verify a live managed station.
   * @param name Interface name. @param events Subscribe before operations. @return Success.
   */
  bool open(const char *name, bool events) {
    index_ = if_nametoindex(name);
    if (!index_ || (control_ = socket_open()) < 0) return false;
    Query discover(GENL_ID_CTRL, CTRL_CMD_GETFAMILY, NLM_F_ACK, ++sequence_);
    discover.add(CTRL_ATTR_FAMILY_NAME, "nl80211", sizeof("nl80211"));
    if (!exchange(discover) || !command(NL80211_CMD_GET_INTERFACE)) return false;
    if (!events) return true;
    if (!scan_group_ || !mlme_group_) { errno = EOPNOTSUPP; return false; }
    events_ = socket_open();
    return events_ >= 0 && !setsockopt(events_, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &scan_group_, sizeof(scan_group_)) &&
        !setsockopt(events_, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &mlme_group_, sizeof(mlme_group_));
  }
  int signal() {
    int dbm = unknown_signal_dbm;
    Query query(family_, NL80211_CMD_GET_STATION, NLM_F_DUMP, ++sequence_);
    query.add(NL80211_ATTR_IFINDEX, &index_, sizeof(index_));
    return exchange(query, nullptr, &dbm) ? dbm : unknown_signal_dbm;
  }
  /** @brief Issue an interface-scoped query.
   * @param cmd Command ID. @param request Optional connection fields. @param rows Optional BSS output.
   * @return Kernel acceptance or complete dump.
   */
  bool command(unsigned cmd, const Request *request = nullptr, Array<WirelessBss> *rows = nullptr) {
    Query query(family_, cmd, rows ? NLM_F_DUMP : NLM_F_ACK, ++sequence_);
    query.add(NL80211_ATTR_IFINDEX, &index_, sizeof(index_));
    if (request) {
      Text ssid;
      if (!decode_ssid(request->b.c_str(), ssid)) { errno = EINVAL; return false; }
      unsigned bytes[6];
      if (sscanf(request->c.c_str(), "%x:%x:%x:%x:%x:%x", &bytes[0], &bytes[1], &bytes[2],
          &bytes[3], &bytes[4], &bytes[5]) != 6) { errno = EINVAL; return false; }
      unsigned char mac[6];
      for (unsigned n = 0; n < 6; ++n) mac[n] = bytes[n];
      uint32_t frequency = strtoul(request->d.c_str(), nullptr, 10), auth = NL80211_AUTHTYPE_OPEN_SYSTEM;
      query.add(NL80211_ATTR_SSID, ssid.c_str(), ssid.size());
      query.add(NL80211_ATTR_MAC, mac, sizeof(mac));
      query.add(NL80211_ATTR_WIPHY_FREQ, &frequency, sizeof(frequency));
      query.add(NL80211_ATTR_AUTH_TYPE, &auth, sizeof(auth));
    }
    if (cmd == NL80211_CMD_DISCONNECT) {
      uint16_t reason = 3;
      query.add(NL80211_ATTR_REASON_CODE, &reason, sizeof(reason));
    }
    return exchange(query, rows);
  }
  /** @brief Wait for interface-scoped completion, preserving the kernel's timeout flag.
   * @param wanted Expected multicast command. @param bssid Expected peer for association, or null.
   * @return Success, or errno for rejection, abort or timeout.
   */
  bool wait(unsigned wanted, const char *bssid = nullptr) {
    unsigned timeout = wanted == NL80211_CMD_NEW_SCAN_RESULTS ? 22000 :
                       wanted == NL80211_CMD_CONNECT ? 35000 : 8000;
    uint64_t deadline = milliseconds() + timeout;
    for (;;) {
      alignas(8) char buffer[16384];
      int received = receive(events_, buffer, sizeof(buffer), deadline);
      if (received < 0) return false;
      unsigned left = static_cast<unsigned>(received);
      for (auto *header = reinterpret_cast<nlmsghdr *>(buffer); NLMSG_OK(header, left);
           header = NLMSG_NEXT(header, left)) {
        if (header->nlmsg_type != family_ || header->nlmsg_len < NLMSG_HDRLEN + GENL_HDRLEN) continue;
        const char *data = reinterpret_cast<const char *>(header) + NLMSG_HDRLEN + GENL_HDRLEN;
        size_t length = header->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
        uint32_t index;
        if (!scalar(attribute(data, length, NL80211_ATTR_IFINDEX), index) || index != index_) continue;
        unsigned cmd = reinterpret_cast<genlmsghdr *>(NLMSG_DATA(header))->cmd;
        if (wanted == NL80211_CMD_NEW_SCAN_RESULTS && cmd == NL80211_CMD_SCAN_ABORTED) { errno = ECANCELED; return false; }
        if (cmd != wanted) continue;
        if (cmd == NL80211_CMD_CONNECT) {
          const nlattr *timeout = attribute(data, length, NL80211_ATTR_TIMED_OUT);
          if (timeout) {
            errno = timeout->nla_len == NLA_HDRLEN ? ETIMEDOUT : EPROTO;
            return false;
          }
          uint16_t status;
          if (!scalar(attribute(data, length, NL80211_ATTR_STATUS_CODE), status)) { errno = EPROTO; return false; }
          if (status) { dprintf(1, "Wi-Fi association rejected (status %u).\n", status); errno = ECONNREFUSED; return false; }
          const nlattr *peer = attribute(data, length, NL80211_ATTR_MAC);
          if (!peer || peer->nla_len != NLA_HDRLEN + 6) { errno = EPROTO; return false; }
          const auto *bytes = reinterpret_cast<const unsigned char *>(peer) + NLA_HDRLEN;
          char address[18];
          snprintf(address, sizeof(address), "%02x:%02x:%02x:%02x:%02x:%02x",
                   bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5]);
          if (!bssid || strcasecmp(address, bssid)) continue;
        }
        return true;
      }
      if (left) { errno = EPROTO; return false; }
    }
  }
};

/** @brief Enable a validated station before scanning or association.
 * @param name Managed interface. @return Success or errno.
 */
bool enable(const char *name) {
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return false;
  ifreq request{};
  snprintf(request.ifr_name, sizeof(request.ifr_name), "%s", name);
  bool ok = !ioctl(fd, SIOCGIFFLAGS, &request);
  if (ok && !(request.ifr_flags & IFF_UP)) {
    request.ifr_flags |= IFF_UP;
    ok = !ioctl(fd, SIOCSIFFLAGS, &request);
  }
  int saved = errno;
  close(fd);
  errno = saved;
  return ok;
}
}
/** @copydoc wireless_interface */
bool wireless_interface(const char *name) { Radio radio; return radio.open(name, false); }

/** @copydoc wireless_signal */
int wireless_signal(const char *name) {
  Radio radio(300);
  return radio.open(name, false) ? radio.signal() : unknown_signal_dbm;
}

/** @copydoc wireless_run */
int wireless_run(const Request &request) {
  Radio radio;
  if (!radio.open(request.a.c_str(), request.op != Op::WifiStatus)) goto failed;
  if (request.op == Op::WifiScan || request.op == Op::WifiConnect) {
    if (!enable(request.a.c_str())) goto failed;
  }
  if (request.op == Op::WifiScan &&
      (!radio.command(NL80211_CMD_TRIGGER_SCAN) || !radio.wait(NL80211_CMD_NEW_SCAN_RESULTS))) goto failed;
  if (request.op == Op::WifiConnect) {
    Array<WirelessBss> rows;
    if (!radio.command(NL80211_CMD_GET_SCAN, nullptr, &rows)) goto failed;
    bool found = false;
    for (size_t n = 0; n < rows.size(); ++n) {
      if (!strcasecmp(rows[n].bssid.c_str(), request.c.c_str()) && !strcasecmp(rows[n].ssid_hex.c_str(), request.b.c_str()) &&
          rows[n].frequency == strtoul(request.d.c_str(), nullptr, 10)) {
        unsigned advertised = static_cast<unsigned>(rows[n].security);
        unsigned wanted = static_cast<unsigned>(request.security);
        if (rows[n].security == WirelessSecurity::Unsupported ||
            (!wanted && advertised) || (wanted && !(advertised & wanted))) {
          errno = EOPNOTSUPP;
          goto failed;
        }
        found = true;
      }
    }
    if (!found) { errno = ENOENT; goto failed; }
    if (request.security != WirelessSecurity::Open || supplicant_present(request.a.c_str())) {
      Text error;
      if (!supplicant_prepare(request.a.c_str())) {
        dprintf(1, "Cannot start the Wi-Fi authentication service.\n");
        goto failed;
      }
      if (!supplicant_connect(request, error)) {
        dprintf(1, "%s\n", error.c_str());
        goto failed;
      }
    } else if (!radio.command(NL80211_CMD_CONNECT, &request) ||
               !radio.wait(NL80211_CMD_CONNECT, request.c.c_str())) goto failed;
  }
  if (request.op == Op::WifiDisconnect) {
    if (supplicant_present(request.a.c_str())) {
      Text error;
      if (!supplicant_disconnect(request.a.c_str(), error)) {
        dprintf(1, "%s\n", error.c_str());
        goto failed;
      }
    } else if (!radio.command(NL80211_CMD_DISCONNECT)) goto failed;
    if (!radio.wait(NL80211_CMD_DISCONNECT)) goto failed;
  }
  {
    Array<WirelessBss> rows;
    if (!radio.command(NL80211_CMD_GET_SCAN, nullptr, &rows)) goto failed;
    for (size_t n = 0; n < rows.size(); ++n) {
      const auto &row = rows[n];
      dprintf(1, "B\t%s\t%u\t%d\t%u\t%u\t%s\t%u\n", row.bssid.c_str(), row.frequency,
              row.signal_mbm, row.capability, row.associated ? 1u : 0u, row.ssid_hex.c_str(),
              static_cast<unsigned>(row.security));
    }
  }
  return 0;
failed:
  dprintf(1, "Wi-Fi operation failed on %s (%d): %s\n", request.a.c_str(), errno, strerror(errno));
  return 1;
}
}
