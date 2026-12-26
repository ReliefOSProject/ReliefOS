#include "model.h"
#include <assert.h>
#include <stdio.h>
using namespace nc;
static Text text(const char *s) {
  Text t;
  assert(t.set(s));
  return t;
}
int main() {
  uint32_t ip = 0;
  assert(ipv4("10.0.2.15", ip) && ip == 0x0a00020f);
  const char *invalid_ips[] = {"",          "1.2.3",      "01.2.3.4",
                               "1.2.3.256", "1.2.3.4;id", "1.2.3.4\n",
                               "-1.2.3.4"};
  for (const char *s : invalid_ips)
    assert(!ipv4(s, ip));
  char out[16];
  format_ip(0xc0a80101, out);
  assert(!strcmp(out, "192.168.1.1"));
  Subnet n{};
  assert(subnet(0xc0a80a7b, 24, n));
  assert(n.mask == 0xffffff00 && n.network == 0xc0a80a00 &&
         n.broadcast == 0xc0a80aff && n.hosts == 254);
  assert(n.first == 0xc0a80a01 && n.last == 0xc0a80afe);
  assert(subnet(0x0a000201, 31, n) && n.hosts == 2 && n.first == 0x0a000200);
  assert(subnet(0x0a000201, 32, n) && n.hosts == 1 && n.first == n.last);
  assert(subnet(0, 0, n) && n.hosts == 4294967294ULL);
  assert(!subnet(1, 33, n));
  Config c;
  Text error, encoded;
  assert(valid_config(c, error));
  c.mode = Mode::Static;
  c.address = 0x0a00020f;
  c.gateway = 0x0a000202;
  assert(!valid_config(c, error)); // Static has no DHCP DNS provider.
  c.dns = Dns::Custom;
  c.servers[0] = 0x01010101;
  c.servers[1] = 0x08080808;
  c.server_count = 2;
  assert(valid_config(c, error));
  assert(serialize_config(c, encoded, error));
  assert(encoded ==
         "version=1\nmode=static\naddress=10.0.2.15\nprefix=24\ngateway=10.0.2."
         "2\ndns_mode=custom\ndns_servers=1.1.1.1 8.8.8.8\n");
  Config decoded;
  assert(!parse_config(text("mode=dhcp\n"), decoded, error));
  assert(parse_config(encoded, decoded, error));
  assert(decoded.address == 0x0a00020f && decoded.server_count == 2);
  assert(!parse_config(text("version=1\nmode=static\n"), decoded, error));
  Text bad = encoded;
  assert(append(bad, "mode=dhcp\n"));
  assert(!parse_config(bad, decoded, error));
  bad = encoded;
  assert(append(bad, "command=id\n"));
  assert(!parse_config(bad, decoded, error));
  c.gateway = 0xc0a80101;
  assert(!valid_config(c, error));
  c.gateway = 0x0a000202;
  c.address = 0x0a000200;
  assert(!valid_config(c, error));
  c.address = 0x0a0002ff;
  assert(!valid_config(c, error));
  assert(target("example.com") && target("10.0.2.2") && !target("-c") &&
         !target("x;id") && !target("a b") && !target("$(id)"));
  Request r;
  r.op = Op::ReadConfig;
  r.a = text("eth1");
  assert(validate(r, error));
  r.a = text("../eth1");
  assert(!validate(r, error));
  r.a = text("eth1");
  r.op = Op::Apply;
  Array<Text> apply_args;
  assert(command(r, apply_args, error));
  assert(apply_args.size() == 2 &&
         apply_args[0] == "/usr/bin/networkctl" && apply_args[1] == "reload");
  r.op = Op::Renew;
  assert(command(r, apply_args, error));
  assert(apply_args.size() == 4 && apply_args[0] == "/usr/bin/networkctl" &&
         apply_args[1] == "renew" && apply_args[2] == "--" && apply_args[3] == "eth1");
  r = Request{};
  r.op = Op::Ping;
  r.a = text("-f");
  assert(!validate(r, error));
  r.a = text("10.0.2.2");
  Array<Text> args;
  assert(command(r, args, error));
  assert(args.size() == 7 && args[0] == "/usr/bin/ping" && args[5] == "--" &&
         args[6] == "10.0.2.2");
  r.op = Op::Tcp;
  r.b = text("65536");
  assert(!validate(r, error));
  r.b = text("443");
  assert(validate(r, error));
  r.op = Op::View;
  r.a = text("../../etc/shadow");
  r.b.clear();
  assert(!validate(r, error));
  r.op = Op::DnsQuery;
  r.a = text("example.com");
  r.b = text("1.1.1.1");
  assert(command(r, args, error));
  assert(args.size() == 5 && args[0] == "/usr/bin/dig" && args[3] == "@1.1.1.1");
  Text body, frame, input;
  assert(encode_request(r, body));
  Request roundtrip;
  assert(decode_request(body, roundtrip) && roundtrip.a == "example.com");
  Text profile, original;
  bool exists;
  assert(encode_profile(true, encoded, decoded, profile));
  assert(decode_profile(profile, exists, original, decoded) && exists &&
         original == encoded && decoded.dns == Dns::Custom);
  Packet p;
  p.id = 42;
  p.body = body;
  assert(encode_packet(p, frame));
  Packet got;
  assert(input.set(frame.c_str(), 9));
  assert(take_packet(input, got) == 0);
  assert(append(input, frame.c_str() + 9, frame.size() - 9));
  assert(take_packet(input, got) == 1 && got.id == 42 && input.empty());
  char invalid[16] = {};
  assert(input.set(invalid, sizeof(invalid)));
  assert(take_packet(input, got) == -1);
  Array<Interface> interfaces;
  Text gateway, dns;
  assert(parse_snapshot(
      text("I\teth0\t10.0.2.15\t255.255.255.0\t52:54:00:12:34:"
           "56\t65\t1500\t4096\t2048\t12\t8\t0\t1\t1\nG\t10.0.2.2\nD\t10.0.2.3\n"),
      interfaces, gateway, dns));
  assert(interfaces.size() == 1 && interfaces[0].rx == 4096 &&
         interfaces[0].tx_errors == 1 && gateway == "10.0.2.2" &&
         dns == "10.0.2.3");
  assert(parse_snapshot(
      text("I\teth0\t10.0.2.15\t255.255.255.0\t-\t65\t1500\t0\t0\t0\t0\t0\t0\t0\n"
           "I\teth1\t192.168.9.2\t255.255.255.0\t-\t65\t1500\t0\t0\t0\t0\t0\t0\t0\n"
           "G\teth0\t10.0.2.2\nG\teth1\t192.168.9.1\n"),
      interfaces, gateway, dns));
  assert(gateway == "10.0.2.2" && interfaces[0].gateway == "10.0.2.2" &&
         interfaces[1].gateway == "192.168.9.1");
  parse_counters("Inter-| Receive | Transmit\n  eth0: 9000 32 2 0 0 0 0 0 5000 "
                 "19 1 0 0 0 0 0\n",
                 interfaces);
  assert(interfaces[0].counters && interfaces[0].rx == 9000 && interfaces[0].tx == 5000 &&
         interfaces[0].rx_errors == 2);
  assert(!interfaces[0].wireless);
  assert(parse_snapshot(text("I\twlan0\t-\t-\t02:51:52:01:00:01\t1\t1500\t0\t0\t0\t0\t0\t0\t1\t1\n"),
                        interfaces, gateway, dns));
  assert(interfaces.size() == 1 && interfaces[0].wireless);
  Text ssid;
  assert(decode_ssid("410042", ssid) && ssid.size() == 3 && !memcmp(ssid.c_str(), "A\0B", 3));
  assert(decode_ssid("-", ssid) && ssid.empty());
  assert(!decode_ssid("0", ssid) && !decode_ssid("zz", ssid));
  Array<WirelessBss> networks;
  assert(parse_wireless(text("B\t02:51:41:00:00:01\t2412\t-4200\t1\t1\t52656c6965665141\n"
                            "B\t02:51:41:00:00:02\t2437\t-6300\t17\t0\t410009ff5c\n"
                            "B\t02:51:41:00:00:03\t2462\t-7100\t1\t0\t-\n"
                            "B\t02:51:41:00:00:04\t2412\t-5000\t1\t0\te4b8ade69687\n"), networks));
  assert(networks.size() == 4 && networks[0].ssid == "ReliefQA" && networks[0].associated);
  assert(networks[1].ssid == "A\\x00\\x09\\xff\\x5c" && networks[1].capability == 17);
  assert(networks[2].ssid == "<hidden>" && networks[3].ssid == "中文");
  const char *bad_rows[] = {
      "B\t02:51:41:00:00:01\t2412\t-4200\t1\t2\t41\n",
      "B\t03:51:41:00:00:01\t2412\t-4200\t1\t0\t41\n",
      "B\t00:00:00:00:00:00\t2412\t-4200\t1\t0\t41\n",
      "B\t+2:51:41:00:00:01\t2412\t-4200\t1\t0\t41\n",
      "B\t02:51:41:00:00:01\t2412\t1\t1\t0\t41\n",
      "B\t02:51:41:00:00:01\t2412\t-4200\t1\t0\t4\n",
      "B\t02:51:41:00:00:01\t2412\t-4200\t1\t0\t41"};
  for (const char *row : bad_rows) {
    assert(!parse_wireless(text(row), networks));
    assert(networks.size() == 4 && networks[0].ssid == "ReliefQA");
  }
  r = Request{};
  r.op = Op::WifiConnect;
  r.a = text("wlan0"); r.b = text("410042"); r.c = text("02:51:41:00:00:01"); r.d = text("2412");
  assert(validate(r, error) && encode_request(r, body) && decode_request(body, roundtrip));
  assert(roundtrip.op == Op::WifiConnect && roundtrip.b == "410042");
  r.security = WirelessSecurity::Wpa2Psk;
  r.password = text("correct horse battery staple");
  assert(validate(r, error) && encode_request(r, body) && decode_request(body, roundtrip));
  assert(roundtrip.security == WirelessSecurity::Wpa2Psk && roundtrip.password == r.password);
  r.password = text("short");
  assert(!validate(r, error));
  r.password = text("pass\nword");
  assert(!validate(r, error));
  r.password = text("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
  assert(validate(r, error));
  r.security = WirelessSecurity::Wpa3Sae;
  r.password = text("p");
  assert(validate(r, error));
  r.password.clear();
  assert(!validate(r, error));
  r.security = WirelessSecurity::Wpa2Wpa3;
  assert(!validate(r, error));
  r.security = WirelessSecurity::Open;
  r.c = text("+2:51:41:00:00:01");
  assert(!validate(r, error));
  r.c = text("02:51:41:00:00:01"); r.d = text("2412;id");
  assert(!validate(r, error));
  r = Request{}; r.op = Op::WifiScan; r.a = text("wlan0");
  assert(validate(r, error));
  r.b = text("extra");
  assert(!validate(r, error));
  r.b.clear(); r.password = text("unexpected");
  assert(!validate(r, error));
  const unsigned char psk_rsn[] = {
      48, 20, 1, 0, 0, 15, 172, 4, 1, 0, 0, 15, 172, 4,
      1, 0, 0, 15, 172, 2, 128, 0};
  unsigned char rsn[sizeof(psk_rsn) + 4];
  memcpy(rsn, psk_rsn, sizeof(psk_rsn));
  assert(wireless_security(rsn, sizeof(psk_rsn), 0) == WirelessSecurity::Wpa2Psk);
  rsn[19] = 8;
  assert(wireless_security(rsn, sizeof(psk_rsn), 0x10) == WirelessSecurity::Wpa3Sae);
  rsn[20] = 0;
  assert(wireless_security(rsn, sizeof(psk_rsn), 0x10) == WirelessSecurity::Unsupported);
  rsn[20] = 128;
  rsn[1] += 4; rsn[14] = 2;
  memcpy(rsn + 20, "\x00\x0f\xac\x02\x80\x00", 6);
  assert(wireless_security(rsn, sizeof(rsn), 0x10) == WirelessSecurity::Wpa2Wpa3);
  rsn[7] = 2;
  assert(wireless_security(rsn, sizeof(rsn), 0x10) == WirelessSecurity::Unsupported);
  assert(wireless_security(nullptr, 0, 0) == WirelessSecurity::Open);
  assert(wireless_security(nullptr, 0, 0x10) == WirelessSecurity::Unsupported);
  assert(wireless_security(psk_rsn, sizeof(psk_rsn) - 1, 0x10) == WirelessSecurity::Unsupported);
  assert(parse_wireless(text("B\t02:51:41:00:00:01\t2412\t-4200\t17\t0\t41\t3\n"), networks));
  assert(networks.size() == 1 && networks[0].security == WirelessSecurity::Wpa2Wpa3);
  assert(!parse_wireless(text("B\t02:51:41:00:00:01\t2412\t-4200\t1\t0\t41\t3\n"), networks));
  assert(networks.size() == 1 && networks[0].security == WirelessSecurity::Wpa2Wpa3);
  puts("PASS Network Controller: IPv4, subnet boundaries, profiles, injection "
       "rejection and fragmented protocol");
}
