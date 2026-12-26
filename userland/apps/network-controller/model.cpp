#include "model.h"
#include <ctype.h>
#include <stdio.h>
namespace nc {
bool append(Text &t, const char *s, size_t n) {
  if (!s || n > MaxPayload || t.size() > MaxPayload - n)
    return false;
  return t.append_bytes(s, n);
}
static bool number(const char *s, unsigned max, unsigned &out) {
  if (!s || !*s)
    return false;
  unsigned n = 0;
  for (; *s; ++s) {
    if (*s < '0' || *s > '9' ||
        n > (max - static_cast<unsigned>(*s - '0')) / 10)
      return false;
    n = n * 10 + *s - '0';
    if (n > max)
      return false;
  }
  out = n;
  return true;
}
bool ipv4(const char *s, uint32_t &out) {
  if (!s)
    return false;
  uint32_t n = 0;
  for (unsigned i = 0; i < 4; ++i) {
    const char *start = s;
    unsigned v = 0, digits = 0;
    while (*s >= '0' && *s <= '9') {
      if (++digits > 3)
        return false;
      v = v * 10 + *s++ - '0';
    }
    if (!digits || v > 255 || (digits > 1 && *start == '0'))
      return false;
    n = (n << 8) | v;
    if (i < 3) {
      if (*s++ != '.')
        return false;
    } else if (*s)
      return false;
  }
  out = n;
  return true;
}
void format_ip(uint32_t ip, char (&s)[16]) {
  snprintf(s, sizeof(s), "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255,
           (ip >> 8) & 255, ip & 255);
}
bool subnet(uint32_t ip, unsigned prefix, Subnet &s) {
  if (prefix > 32)
    return false;
  s.mask = prefix ? 0xffffffffu << (32 - prefix) : 0;
  s.network = ip & s.mask;
  s.broadcast = s.network | ~s.mask;
  s.hosts = prefix >= 31 ? 1ULL << (32 - prefix) : (1ULL << (32 - prefix)) - 2;
  s.first = s.network + (prefix < 31);
  s.last = s.broadcast - (prefix < 31);
  return true;
}
static bool unicast(uint32_t ip) { return ip && ip < 0xe0000000u; }
static bool fail(Text &e, const char *s) {
  e.set(s);
  return false;
}
bool valid_config(const Config &c, Text &e) {
  if (c.mode < Mode::Dhcp || c.mode > Mode::Disabled ||
      c.dns < Dns::Automatic || c.dns > Dns::Cloudflare || c.prefix > 32 ||
      c.server_count > 3)
    return fail(e, N_("Invalid network profile."));
  if (c.mode == Mode::Static) {
    Subnet s{};
    subnet(c.address, c.prefix, s);
    if (!unicast(c.address) || (c.address >> 24) == 127 ||
        (c.prefix < 31 && (c.address == s.network || c.address == s.broadcast)))
      return fail(e, N_("Enter a usable static IPv4 address and prefix."));
    if (c.gateway && (!unicast(c.gateway) || c.gateway == c.address ||
                      (c.gateway & s.mask) != s.network ||
                      (c.prefix < 31 &&
                       (c.gateway == s.network || c.gateway == s.broadcast))))
      return fail(
          e,
          N_("The gateway must be a different usable address in the same subnet."));
    if (c.dns == Dns::Automatic)
      return fail(e, N_("Static mode requires custom or Cloudflare DNS."));
  }
  if (c.dns == Dns::Custom) {
    if (!c.server_count)
      return fail(e, N_("Enter one to three IPv4 DNS servers."));
    for (unsigned i = 0; i < c.server_count; ++i)
      if (!unicast(c.servers[i]))
        return fail(e, N_("Enter one to three IPv4 DNS servers."));
  } else if (c.server_count)
    return fail(e, N_("Only custom DNS accepts server addresses."));
  return true;
}
bool serialize_config(const Config &c, Text &t, Text &e) {
  if (!valid_config(c, e))
    return false;
  char ip[16], gw[16], b[512], dns[64] = {};
  format_ip(c.address, ip);
  format_ip(c.gateway, gw);
  for (unsigned i = 0; i < c.server_count; ++i) {
    char s[16];
    format_ip(c.servers[i], s);
    if (i)
      strcat(dns, " ");
    strcat(dns, s);
  }
  snprintf(b, sizeof(b),
           "version=1\nmode=%s\naddress=%s\nprefix=%u\ngateway=%s\ndns_mode=%"
           "s\ndns_servers=%s\n",
           c.mode == Mode::Dhcp     ? "dhcp"
           : c.mode == Mode::Static ? "static"
                                    : "disabled",
           ip, c.prefix, gw,
           c.dns == Dns::Automatic ? "automatic"
           : c.dns == Dns::Custom  ? "custom"
                                   : "cloudflare",
           dns);
  return t.set(b);
}
bool parse_config(const Text &t, Config &out, Text &e) {
  if (t.empty() || t.size() > MaxConfig || strlen(t.c_str()) != t.size())
    return fail(e, N_("Invalid network profile."));
  Config c;
  unsigned seen = 0;
  const char *s = t.c_str();
  while (*s) {
    const char *end = strchr(s, '\n');
    if (!end)
      end = s + strlen(s);
    size_t n = end - s;
    if (n && s[0] != '#') {
      if (n > 255)
        return fail(e, N_("Invalid network profile."));
      char line[256];
      memcpy(line, s, n);
      line[n] = 0;
      char *v = strchr(line, '=');
      if (!v)
        return fail(e, N_("Invalid network profile."));
      *v++ = 0;
      unsigned bit = 0;
      if (!strcmp(line, "version")) {
        bit = 1;
        if (strcmp(v, "1"))
          return fail(e, N_("Unsupported network profile version."));
      } else if (!strcmp(line, "mode")) {
        bit = 2;
        if (!strcmp(v, "dhcp"))
          c.mode = Mode::Dhcp;
        else if (!strcmp(v, "static"))
          c.mode = Mode::Static;
        else if (!strcmp(v, "disabled"))
          c.mode = Mode::Disabled;
        else
          return fail(e, N_("Invalid network profile."));
      } else if (!strcmp(line, "address")) {
        bit = 4;
        if (!ipv4(v, c.address))
          return fail(e, N_("Invalid IPv4 address."));
      } else if (!strcmp(line, "prefix")) {
        bit = 8;
        if (!number(v, 32, c.prefix))
          return fail(e, N_("Invalid IPv4 prefix."));
      } else if (!strcmp(line, "gateway")) {
        bit = 16;
        if (!ipv4(v, c.gateway))
          return fail(e, N_("Invalid IPv4 gateway."));
      } else if (!strcmp(line, "dns_mode")) {
        bit = 32;
        if (!strcmp(v, "automatic"))
          c.dns = Dns::Automatic;
        else if (!strcmp(v, "custom"))
          c.dns = Dns::Custom;
        else if (!strcmp(v, "cloudflare"))
          c.dns = Dns::Cloudflare;
        else
          return fail(e, N_("Invalid DNS policy."));
      } else if (!strcmp(line, "dns_servers")) {
        bit = 64;
        while (*v) {
          if (c.server_count >= 3)
            return fail(e, N_("Enter one to three IPv4 DNS servers."));
          char *space = strchr(v, ' ');
          if (space)
            *space = 0;
          if (!ipv4(v, c.servers[c.server_count++]))
            return fail(e, N_("Invalid DNS server."));
          if (!space)
            break;
          v = space + 1;
          if (!*v)
            return fail(e, N_("Invalid DNS server."));
        }
      } else
        return fail(e, N_("Unknown network profile field."));
      if (seen & bit)
        return fail(e, N_("Duplicate network profile field."));
      seen |= bit;
    }
    s = *end ? end + 1 : end;
  }
  if (seen != 127)
    return fail(e, N_("Incomplete network profile."));
  if (!valid_config(c, e))
    return false;
  out = c;
  return true;
}
bool target(const char *s) {
  if (!s || !isalnum(static_cast<unsigned char>(*s)) || strlen(s) > 253)
    return false;
  for (; *s; ++s)
    if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
          (*s >= '0' && *s <= '9') || *s == '.' || *s == '-'))
      return false;
  return true;
}
bool interface_name(const char *s) {
  if (!s || !*s || strlen(s) > 15)
    return false;
  for (; *s; ++s)
    if (!isalnum(static_cast<unsigned char>(*s)) && *s != '_' && *s != '-' &&
        *s != '.')
      return false;
  return true;
}
bool ethernet_name(const char *s) {
  if (s && !strncmp(s, "en", 2) && s[2] && interface_name(s))
    return true;
  if (!s || strncmp(s, "eth", 3) || !s[3] || strlen(s) > 15 ||
      (s[3] == '0' && s[4]))
    return false;
  for (s += 3; *s; ++s)
    if (*s < '0' || *s > '9')
      return false;
  return true;
}
static bool optional_ethernet(const Text &s) {
  return s.empty() || ethernet_name(s.c_str());
}
/** @brief Validate a unicast BSSID in canonical hexadecimal notation.
 * @param text NUL-terminated address. @return True for a nonzero unicast address.
 */
static bool bssid(const char *text) {
  if (strlen(text) != 17) return false;
  for (unsigned n = 0; n < 17; ++n)
    if (n % 3 == 2 ? text[n] != ':' : !strchr("0123456789abcdefABCDEF", text[n])) return false;
  unsigned bytes[6];
  int length = 0;
  if (strlen(text) != 17 || sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x%n", &bytes[0],
      &bytes[1], &bytes[2], &bytes[3], &bytes[4], &bytes[5], &length) != 6 || length != 17)
    return false;
  return !(bytes[0] & 1) && (bytes[0] | bytes[1] | bytes[2] | bytes[3] | bytes[4] | bytes[5]);
}
/** @copydoc decode_ssid */
bool decode_ssid(const char *hex, Text &out) {
  if (!hex) return false;
  if (!strcmp(hex, "-")) { out.clear(); return true; }
  size_t size = strlen(hex);
  if (!size || size > 64 || (size & 1) || strspn(hex, "0123456789abcdefABCDEF") != size)
    return false;
  char bytes[32];
  for (size_t n = 0; n < size / 2; ++n) {
    char pair[3] = {hex[2 * n], hex[2 * n + 1], 0};
    bytes[n] = static_cast<char>(strtoul(pair, nullptr, 16));
  }
  return out.set(bytes, size / 2);
}
/** @brief Read a bounded little-endian RSN count.
 * @param cursor Updated byte cursor. @param left Updated remaining bytes.
 * @param value Decoded count. @return True when two bytes are available.
 */
static bool rsn_count(const unsigned char *&cursor, size_t &left, unsigned &value) {
  if (left < 2) return false;
  value = cursor[0] | unsigned(cursor[1]) << 8;
  cursor += 2;
  left -= 2;
  return true;
}
/** @brief Classify a single RSN IE after checking all variable-length fields.
 * @param cursor RSN payload. @param left Payload bytes. @return Supported policy bits.
 */
static WirelessSecurity rsn_security(const unsigned char *cursor, size_t left) {
  unsigned count;
  if (!rsn_count(cursor, left, count) || count != 1 || left < 4 ||
      memcmp(cursor, "\x00\x0f\xac\x04", 4)) return WirelessSecurity::Unsupported;
  cursor += 4; left -= 4;
  if (!rsn_count(cursor, left, count) || !count || count > left / 4)
    return WirelessSecurity::Unsupported;
  bool ccmp = false;
  for (unsigned n = 0; n < count; ++n, cursor += 4, left -= 4)
    ccmp |= !memcmp(cursor, "\x00\x0f\xac\x04", 4);
  if (!ccmp || !rsn_count(cursor, left, count) || !count || count > left / 4)
    return WirelessSecurity::Unsupported;
  unsigned personal = 0;
  for (unsigned n = 0; n < count; ++n, cursor += 4, left -= 4) {
    if (!memcmp(cursor, "\x00\x0f\xac\x02", 4)) personal |= 1;
    if (!memcmp(cursor, "\x00\x0f\xac\x08", 4)) personal |= 2;
  }
  unsigned capabilities = 0;
  if (left && !rsn_count(cursor, left, capabilities)) return WirelessSecurity::Unsupported;
  if (!(capabilities & (1u << 7))) personal &= ~2u;
  if ((capabilities & (1u << 6)) && !(capabilities & (1u << 7)))
    return WirelessSecurity::Unsupported;
  if (left) {
    if (!rsn_count(cursor, left, count) || count > left / 16) return WirelessSecurity::Unsupported;
    cursor += count * 16; left -= count * 16;
  }
  if (left && (left != 4 || memcmp(cursor, "\x00\x0f\xac\x06", 4)))
    return WirelessSecurity::Unsupported;
  return personal ? static_cast<WirelessSecurity>(personal) : WirelessSecurity::Unsupported;
}
/** @copydoc wireless_security */
WirelessSecurity wireless_security(const unsigned char *ies, size_t size, unsigned capability) {
  WirelessSecurity security = capability & 0x10 ? WirelessSecurity::Unsupported : WirelessSecurity::Open;
  bool found = false;
  if (!ies && size) return WirelessSecurity::Unsupported;
  while (size >= 2) {
    unsigned length = ies[1];
    if (length + 2 > size) return WirelessSecurity::Unsupported;
    if (ies[0] == 48) {
      if (found) return WirelessSecurity::Unsupported;
      found = true;
      security = rsn_security(ies + 2, length);
    } else if (!found && ies[0] == 221 && length >= 4 && !memcmp(ies + 2, "\x00\x50\xf2\x01", 4)) {
      security = WirelessSecurity::Unsupported;
    }
    ies += length + 2; size -= length + 2;
  }
  return size ? WirelessSecurity::Unsupported : security;
}
/** @copydoc wireless_security_name */
const char *wireless_security_name(WirelessSecurity security) {
  switch (security) {
  case WirelessSecurity::Open: return N_("Open network");
  case WirelessSecurity::Wpa2Psk: return N_("WPA2-Personal");
  case WirelessSecurity::Wpa3Sae: return N_("WPA3-Personal");
  case WirelessSecurity::Wpa2Wpa3: return N_("WPA2/WPA3-Personal");
  case WirelessSecurity::Unsupported: return N_("Unsupported security");
  }
  return N_("Unsupported security");
}
/** @copydoc parse_wireless */
bool parse_wireless(const Text &text, Array<WirelessBss> &out) {
  Array<WirelessBss> next;
  const char *cursor = text.c_str();
  while (*cursor) {
    const char *end = strchr(cursor, '\n');
    if (!end || end - cursor > 200 || next.size() >= 256) return false;
    char row[201], mac[18], hex[65];
    memcpy(row, cursor, end - cursor);
    row[end - cursor] = 0;
    WirelessBss item;
    unsigned associated;
    int used = 0;
    if (sscanf(row, "B\t%17s\t%u\t%d\t%u\t%u\t%64s%n", mac, &item.frequency,
        &item.signal_mbm, &item.capability, &associated, hex, &used) != 6 ||
        !bssid(mac) || !item.frequency || item.frequency > 100000 ||
        associated > 1 || item.capability > 65535 || item.signal_mbm > 0 || item.signal_mbm < -20000)
      return false;
    unsigned security = item.capability & 0x10 ? 4u : 0u;
    if (row[used] && (row[used] != '\t' || !number(row + used + 1, 4, security))) return false;
    if (bool(item.capability & 0x10) != bool(security)) return false;
    item.security = static_cast<WirelessSecurity>(security);
    Text binary;
    if (!decode_ssid(hex, binary) || !item.ssid_hex.set(hex) || !item.bssid.set(mac)) return false;
    item.associated = associated;
    /* Keep valid UTF-8 intact. Escape control bytes and malformed sequences. */
    for (size_t n = 0; n < binary.size();) {
      const auto *bytes = reinterpret_cast<const unsigned char *>(binary.c_str());
      unsigned c = bytes[n], width = c < 0x80 ? 1 : c >= 0xc2 && c <= 0xdf ? 2 :
          c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
      bool valid = width && n + width <= binary.size();
      for (unsigned k = 1; valid && k < width; ++k) valid = (bytes[n + k] & 0xc0) == 0x80;
      if (valid && width >= 3) valid = (c != 0xe0 || bytes[n+1] >= 0xa0) &&
          (c != 0xed || bytes[n+1] < 0xa0) && (c != 0xf0 || bytes[n+1] >= 0x90) &&
          (c != 0xf4 || bytes[n+1] < 0x90);
      if (valid && c >= 32 && c != 127 && c != '\\') {
        if (!append(item.ssid, binary.c_str() + n, width)) return false;
        n += width;
      } else {
        char escaped[5];
        snprintf(escaped, sizeof(escaped), "\\x%02x", c);
        if (!append(item.ssid, escaped)) return false;
        ++n;
      }
    }
    if (item.ssid.empty() && !item.ssid.set("<hidden>")) return false;
    if (!next.push(item)) return false;
    cursor = end + 1;
  }
  out.swap(next);
  return true;
}
/** @brief Validate each worker operation and its bounded fields.
 * @param r Untrusted decoded request. @param e Writable diagnostic. @return Validity.
 */
bool validate(const Request &r, Text &e) {
  const Text *fields[] = {&r.a, &r.b, &r.c, &r.d, &r.password};
  for (auto f : fields)
    if (f->size() > MaxConfig || strlen(f->c_str()) != f->size())
      return fail(e, N_("Invalid network request."));
  if (r.op != Op::WifiConnect && (r.security != WirelessSecurity::Open || !r.password.empty()))
    return fail(e, N_("Invalid network credentials."));
  bool ok = false;
  uint32_t ip;
  unsigned port;
  Config config;
  Text ssid;
  switch (r.op) {
  case Op::WifiStatus:
  case Op::WifiScan:
  case Op::WifiDisconnect:
    ok = interface_name(r.a.c_str()) && r.b.empty() && r.c.empty() && r.d.empty();
    break;
  case Op::WifiConnect:
    ok = interface_name(r.a.c_str()) && decode_ssid(r.b.c_str(), ssid) && !ssid.empty() &&
         bssid(r.c.c_str()) && number(r.d.c_str(), 100000, port) && port;
    if (r.security == WirelessSecurity::Open) ok &= r.password.empty();
    else if (r.security == WirelessSecurity::Wpa2Psk)
      ok &= (r.password.size() >= 8 && r.password.size() <= 63) ||
            (r.password.size() == 64 && strspn(r.password.c_str(), "0123456789abcdefABCDEF") == 64);
    else if (r.security == WirelessSecurity::Wpa3Sae)
      ok &= !r.password.empty() && r.password.size() <= MaxWifiPassword;
    else ok = false;
    if (r.security == WirelessSecurity::Wpa2Psk)
      for (size_t n = 0; n < r.password.size(); ++n) {
        unsigned char byte = r.password.c_str()[n];
        if (byte < 32 || byte == 127) ok = false;
      }
    break;
  case Op::Snapshot:
  case Op::Cancel:
  case Op::Quit:
    ok = r.a.empty() && r.b.empty() && r.c.empty() && r.d.empty();
    break;
  case Op::ReadConfig:
  case Op::Apply:
  case Op::Renew:
    ok = optional_ethernet(r.a) && r.b.empty() && r.c.empty() && r.d.empty();
    break;
  case Op::WriteConfig:
    ok = (r.c == "0" || r.c == "1") && optional_ethernet(r.d) &&
         parse_config(r.a, config, e);
    break;
  case Op::RestoreConfig:
    ok = r.a.empty() && (r.c == "0" || r.c == "1") && optional_ethernet(r.d);
    break;
  case Op::View:
    ok = (r.a == "routes" || r.a == "arp" || r.a == "connections" ||
          r.a == "lease" || r.a == "log" || r.a == "resolver" ||
          r.a == "report") &&
         (r.a == "lease" ? optional_ethernet(r.b) : r.b.empty()) &&
         r.c.empty() && r.d.empty();
    break;
  case Op::Ping:
    ok = target(r.a.c_str()) && r.b.empty() && r.c.empty() && r.d.empty();
    break;
  case Op::DnsQuery:
    ok = target(r.a.c_str()) &&
         (r.b.empty() || (ipv4(r.b.c_str(), ip) && unicast(ip))) &&
         r.c.empty() && r.d.empty();
    break;
  case Op::Tcp:
    ok = target(r.a.c_str()) && number(r.b.c_str(), 65535, port) && port &&
         r.c.empty() && r.d.empty();
    break;
  }
  return ok || fail(e, N_("Invalid or unsupported network request."));
}
static bool arg(Array<Text> &v, const char *s) {
  Text t;
  return t.set(s) && v.push(t);
}
bool command(const Request &r, Array<Text> &v, Text &e) {
  v.clear();
  if (!validate(r, e))
    return false;
  const char *iface = r.a.empty() ? "eth0" : r.a.c_str();
  if (r.op == Op::Apply)
    return arg(v, "/usr/bin/networkctl") && arg(v, "reload");
  if (r.op == Op::Renew)
    return arg(v, "/usr/bin/networkctl") && arg(v, "renew") && arg(v, "--") && arg(v, iface);
  if (r.op == Op::Ping)
    return arg(v, "/usr/bin/ping") && arg(v, "-c") && arg(v, "4") &&
           arg(v, "-W") && arg(v, "2") && arg(v, "--") && arg(v, r.a.c_str());
  if (r.op == Op::DnsQuery) {
    if (r.b.empty())
      return arg(v, "/usr/bin/resolvectl") && arg(v, "query") &&
             arg(v, "--") && arg(v, r.a.c_str());
    char server[17];
    snprintf(server, sizeof(server), "@%s", r.b.c_str());
    return arg(v, "/usr/bin/dig") && arg(v, "+time=3") && arg(v, "+tries=1") &&
           arg(v, server) && arg(v, r.a.c_str());
  }
  if (r.op == Op::View) {
    if (r.a == "lease")
      return arg(v, "/usr/bin/networkctl") && arg(v, "--no-pager") &&
             arg(v, "status") && arg(v, "--") && arg(v, r.b.empty() ? "eth0" : r.b.c_str());
    if (r.a == "log")
      return arg(v, "/usr/bin/journalctl") && arg(v, "-b") && arg(v, "--no-pager") &&
             arg(v, "-n") && arg(v, "150") && arg(v, "-u") &&
             arg(v, "systemd-networkd.service") && arg(v, "-u") &&
             arg(v, "systemd-resolved.service");
    if (r.a == "resolver")
      return arg(v, "/usr/bin/resolvectl") && arg(v, "--no-pager") && arg(v, "status");
  }
  return fail(e, N_("This operation does not execute a command."));
}
static bool u32(Text &b, unsigned v) {
  uint32_t n = v;
  return append(b, reinterpret_cast<const char *>(&n), 4);
}
static bool field(Text &b, const Text &s) {
  return u32(b, s.size()) && append(b, s.c_str(), s.size());
}
bool encode_request(const Request &r, Text &b) {
  b.clear();
  return u32(b, static_cast<unsigned>(r.op)) && field(b, r.a) &&
         field(b, r.b) && field(b, r.c) && field(b, r.d) &&
         ((r.security == WirelessSecurity::Open && r.password.empty()) ||
          (u32(b, static_cast<unsigned>(r.security)) && field(b, r.password))) &&
         b.size() <= MaxPayload;
}
static bool read32(const char *&p, size_t &left, unsigned &v) {
  if (left < 4)
    return false;
  uint32_t n;
  memcpy(&n, p, 4);
  v = n;
  p += 4;
  left -= 4;
  return true;
}
/** @copydoc decode_request */
bool decode_request(const Text &b, Request &r) {
  const char *p = b.c_str();
  size_t n = b.size();
  unsigned op, len;
  Request next;
  if (!read32(p, n, op) || op < static_cast<unsigned>(Op::Snapshot) ||
      op > static_cast<unsigned>(Op::WifiDisconnect))
    return false;
  next.op = static_cast<Op>(op);
  Text *fields[] = {&next.a, &next.b, &next.c, &next.d};
  for (auto *f : fields) {
    if (!read32(p, n, len) || len > n || !f->set(p, len))
      return false;
    p += len;
    n -= len;
  }
  if (n) {
    unsigned security;
    if (!read32(p, n, security) || security > 2 || !read32(p, n, len) ||
        len > n || len > MaxWifiPassword || !next.password.set(p, len)) return false;
    next.security = static_cast<WirelessSecurity>(security);
    p += len; n -= len;
  }
  Text error;
  if (n || !validate(next, error))
    return false;
  r = static_cast<Request &&>(next);
  return true;
}
bool encode_packet(const Packet &p, Text &b) {
  b.clear();
  return p.body.size() <= MaxPayload && u32(b, 0x4e435452) &&
         u32(b, p.body.size()) && u32(b, static_cast<unsigned>(p.kind)) &&
         u32(b, p.id) && append(b, p.body.c_str(), p.body.size());
}
int take_packet(Text &b, Packet &result) {
  if (b.size() < 16)
    return 0;
  const char *p = b.c_str();
  size_t left = b.size();
  unsigned magic, len, kind, id;
  if (!read32(p, left, magic) || !read32(p, left, len) ||
      !read32(p, left, kind) || !read32(p, left, id))
    return -1;
  if (magic != 0x4e435452 || len > MaxPayload || kind < 1 || kind > 4)
    return -1;
  if (left < len)
    return 0;
  Packet next;
  next.kind = static_cast<Kind>(kind);
  next.id = id;
  Text rest;
  if (!next.body.set(p, len) || !rest.set(p + len, left - len))
    return -1;
  result = static_cast<Packet &&>(next);
  b = rest;
  return 1;
}

bool encode_profile(bool exists, const Text &original, const Config &config,
                    Text &out) {
  Text canonical, error;
  if (original.size() > MaxConfig || (!exists && !original.empty()) ||
      !serialize_config(config, canonical, error))
    return false;
  out.clear();
  return u32(out, exists ? 1 : 0) && field(out, original) &&
         field(out, canonical);
}
bool decode_profile(const Text &body, bool &exists, Text &original,
                    Config &config) {
  const char *p = body.c_str();
  size_t left = body.size();
  unsigned flag, len;
  Text raw, canonical, error;
  Config next;
  if (!read32(p, left, flag) || flag > 1 || !read32(p, left, len) ||
      len > left || len > MaxConfig || !raw.set(p, len))
    return false;
  p += len;
  left -= len;
  if (!read32(p, left, len) || len != left || len > MaxConfig ||
      !canonical.set(p, len) || !parse_config(canonical, next, error) ||
      (!flag && !raw.empty()))
    return false;
  exists = flag != 0;
  original = raw;
  config = next;
  return true;
}
void parse_counters(const char *s, Array<Interface> &interfaces) {
  while (s && *s) {
    const char *end = strchr(s, '\n');
    if (!end)
      end = s + strlen(s);
    const char *colon = static_cast<const char *>(memchr(s, ':', end - s));
    if (colon) {
      const char *name = s;
      while (name < colon && *name == ' ')
        ++name;
      size_t len = colon - name;
      unsigned long long v[16]{};
      if (sscanf(colon + 1,
                 "%llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu "
                 "%llu %llu %llu %llu",
                 &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8],
                 &v[9], &v[10], &v[11], &v[12], &v[13], &v[14], &v[15]) == 16)
        for (size_t i = 0; i < interfaces.size(); ++i)
          if (interfaces[i].name.size() == len &&
              !memcmp(interfaces[i].name.c_str(), name, len)) {
            interfaces[i].counters = true;
            interfaces[i].rx = v[0];
            interfaces[i].rx_packets = v[1];
            interfaces[i].rx_errors = v[2];
            interfaces[i].tx = v[8];
            interfaces[i].tx_packets = v[9];
            interfaces[i].tx_errors = v[10];
          }
    }
    s = *end ? end + 1 : end;
  }
}
/** @copydoc parse_snapshot */
bool parse_snapshot(const Text &t, Array<Interface> &out, Text &gateway,
                    Text &dns) {
  Array<Interface> next;
  Text g, d;
  const char *s = t.c_str();
  while (*s) {
    const char *end = strchr(s, '\n');
    if (!end)
      end = s + strlen(s);
    if (end - s > 1023)
      return false;
    char line[1024];
    memcpy(line, s, end - s);
    line[end - s] = 0;
    if (line[0] == 'I' && line[1] == '\t') {
      char name[16], ip[16], mask[16], mac[32];
      unsigned flags, mtu, counters;
      unsigned long long rx, tx, rp, tp, re, te;
      int used = 0;
      if (sscanf(line + 2,
                 "%15s %15s %15s %31s %u %u %llu %llu %llu %llu %llu %llu %u%n",
                 name, ip, mask, mac, &flags, &mtu, &rx, &tx, &rp, &tp, &re,
                 &te, &counters, &used) != 13 ||
          !interface_name(name) || next.size() >= 64)
        return false;
      Interface i;
      if (line[used + 2]) {
        unsigned wireless;
        int extra = 0;
        if (sscanf(line + used + 2, "\t%u%n", &wireless, &extra) != 1 ||
            line[used + 2 + extra] || wireless > 1) return false;
        i.wireless = wireless != 0;
      }
      if (!i.name.set(name) || !i.address.set(ip) || !i.mask.set(mask) ||
          !i.mac.set(mac))
        return false;
      i.counters = counters != 0;
      i.flags = flags;
      i.mtu = mtu;
      i.rx = rx;
      i.tx = tx;
      i.rx_packets = rp;
      i.tx_packets = tp;
      i.rx_errors = re;
      i.tx_errors = te;
      if (!next.push(i))
        return false;
    } else if (line[0] == 'G' && line[1] == '\t') {
      const char *name = line + 2;
      char *address = strchr(line + 2, '\t');
      if (address)
        *address++ = 0;
      else {
        address = line + 2;
        name = "eth0";
      }
      uint32_t ip;
      if (!interface_name(name) || !ipv4(address, ip))
        return false;
      if (!strcmp(name, "eth0") && g.empty() && !g.set(address))
        return false;
      for (size_t n = 0; n < next.size(); ++n)
        if (next[n].name == name && next[n].gateway.empty() &&
            !next[n].gateway.set(address))
          return false;
    } else if (line[0] == 'D' && line[1] == '\t') {
      if (!d.empty() && !append(d, ", "))
        return false;
      if (!append(d, line + 2))
        return false;
    } else
      return false;
    s = *end ? end + 1 : end;
  }
  out.swap(next);
  gateway = g;
  dns = d;
  return true;
}
} // namespace nc
