#ifndef NETWORK_CONTROLLER_MODEL_H
#define NETWORK_CONTROLLER_MODEL_H
#include "storage.h"
#ifndef N_
#define N_(text) text
#endif
namespace nc {
constexpr size_t MaxPayload = 1024 * 1024, MaxConfig = 16384;
constexpr const char *WorkerPath =
    "/usr/libexec/reliefos/network-configuration";
enum class Mode { Dhcp, Static, Disabled };
enum class Dns { Automatic, Custom, Cloudflare };
struct Config {
  Mode mode = Mode::Dhcp;
  uint32_t address = 0, gateway = 0, servers[3]{};
  unsigned prefix = 24, server_count = 0;
  Dns dns = Dns::Automatic;
};
struct Subnet {
  uint32_t mask, network, broadcast, first, last;
  uint64_t hosts;
};
bool ipv4(const char *, uint32_t &);
void format_ip(uint32_t, char (&)[16]);
bool subnet(uint32_t, unsigned, Subnet &);
bool valid_config(const Config &, Text &);
bool parse_config(const Text &, Config &, Text &);
bool serialize_config(const Config &, Text &, Text &);
bool target(const char *);
bool interface_name(const char *);
bool ethernet_name(const char *);
bool append(Text &, const char *, size_t);
inline bool append(Text &t, const char *s) { return append(t, s, strlen(s)); }
enum class Op : unsigned {
  Snapshot = 1,
  ReadConfig,
  WriteConfig,
  RestoreConfig,
  Apply,
  Renew,
  View,
  Ping,
  DnsQuery,
  Tcp,
  Cancel,
  Quit,
  WifiStatus,
  WifiScan,
  WifiConnect,
  WifiDisconnect
};
enum class Kind : unsigned { Request = 1, Output, Done, Ready };
/** @brief Supported personal RSN policies and scan-only security classifications. */
enum class WirelessSecurity : unsigned {
  Open = 0, Wpa2Psk = 1, Wpa3Sae = 2, Wpa2Wpa3 = 3, Unsupported = 4
};
constexpr size_t MaxWifiPassword = 255;
struct Request {
  Op op = Op::Snapshot;
  Text a, b, c, d;
  WirelessSecurity security = WirelessSecurity::Open;
  Text password;
};
struct Packet {
  Kind kind = Kind::Request;
  unsigned id = 0;
  Text body;
};
bool validate(const Request &, Text &);
bool command(const Request &, Array<Text> &, Text &);
bool encode_request(const Request &, Text &);
/** @brief Decode the bounded worker protocol, including wireless operation identifiers.
 * @param b Encoded request body. @param r Receives a completely decoded request.
 * @return True for valid framing and a recognized operation identifier.
 */
bool decode_request(const Text &b, Request &r);
bool encode_packet(const Packet &, Text &);
int take_packet(Text &, Packet &);
bool encode_profile(bool exists, const Text &original, const Config &, Text &);
bool decode_profile(const Text &, bool &exists, Text &original, Config &);
struct Interface {
  bool counters = false, wireless = false;
  Text name, address, mask, mac, gateway;
  unsigned flags = 0, mtu = 0;
  uint64_t rx = 0, tx = 0, rx_packets = 0, tx_packets = 0, rx_errors = 0,
           tx_errors = 0;
};
/** @brief One scanned BSS, with a binary-safe SSID identity and a display label. */
struct WirelessBss {
  Text ssid_hex, ssid, bssid;
  unsigned frequency = 0, capability = 0;
  int signal_mbm = 0;
  bool associated = false;
  WirelessSecurity security = WirelessSecurity::Open;
};
/** @brief Classify checked RSN advertisements without enabling legacy ciphers.
 * @param ies Complete beacon or probe-response IEs. @param size Byte length.
 * @param capability AP capability bits. @return Supported personal policy or scan-only status.
 */
WirelessSecurity wireless_security(const unsigned char *ies, size_t size, unsigned capability);
/** @brief Name a scanned security policy for translation at the UI boundary.
 * @param security Scanned policy. @return Static translatable label.
 */
const char *wireless_security_name(WirelessSecurity security);
/** @brief Validate and decode an SSID hex string.
 * @param hex Even-length hex, or '-' for an empty SSID. @param out Binary result.
 * @return True for at most 32 decoded bytes.
 */
bool decode_ssid(const char *hex, Text &out);
/** @brief Parse bounded wireless worker rows, committing only a complete valid response.
 * @param text Worker response. @param out Replaced results on success. @return Validity.
 */
bool parse_wireless(const Text &text, Array<WirelessBss> &out);
/** @brief Decode interface snapshots, accepting legacy rows and wireless identity fields.
 * @param t Worker response. @param out Replaced interfaces on success.
 * @param gateway Replaced IPv4 gateway. @param dns Replaced DNS description.
 * @return True for a complete valid response.
 */
bool parse_snapshot(const Text &t, Array<Interface> &out, Text &gateway, Text &dns);
void parse_counters(const char *, Array<Interface> &);
} // namespace nc
#endif
