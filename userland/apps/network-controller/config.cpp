#include "config.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace nc {
namespace {
constexpr const char *Absent = "NETWORK-CONTROLLER-ABSENT\n";
bool failure(Text &error, const char *what) {
  char b[512];
  snprintf(b, sizeof(b), "%s: %s", what, strerror(errno));
  error.set(b);
  return false;
}
bool safe(const struct stat &st) {
  return S_ISREG(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 0022);
}
int directory(const char *path, Text &error) {
  int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  struct stat st{};
  if (fd < 0) {
    failure(error, "Cannot open network configuration directory");
    return -1;
  }
  if (fstat(fd, &st) < 0 || st.st_uid != geteuid() || (st.st_mode & 0022)) {
    close(fd);
    errno = EPERM;
    failure(error, "Unsafe configuration directory");
    return -1;
  }
  return fd;
}
bool load(int dir, const char *name, Snapshot &out, Text &error) {
  Snapshot next;
  int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    if (errno == ENOENT) {
      out = next;
      return true;
    }
    return failure(error, "Cannot read network configuration");
  }
  struct stat st{};
  bool ok = fstat(fd, &st) == 0 && safe(st) && st.st_size >= 0 &&
            static_cast<uint64_t>(st.st_size) <= MaxConfig;
  if (!ok) {
    close(fd);
    errno = EPERM;
    return failure(error, "Unsafe network configuration file");
  }
  char b[4096];
  while (ok) {
    ssize_t n = read(fd, b, sizeof(b));
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0) {
      ok = false;
      break;
    }
    if (!n)
      break;
    if (next.bytes.size() + n > MaxConfig || memchr(b, 0, n) ||
        !append(next.bytes, b, n)) {
      errno = EFBIG;
      ok = false;
      break;
    }
  }
  int saved = errno;
  if (close(fd) < 0 && ok) {
    saved = errno;
    ok = false;
  }
  errno = saved;
  if (!ok)
    return failure(error, "Cannot read network configuration");
  next.exists = true;
  out = next;
  return true;
}
bool atomic(int dir, const char *name, const Text &bytes, Text &error) {
  Snapshot existing;
  if (!load(dir, name, existing, error))
    return false;
  static unsigned serial;
  char temporary[96];
  int fd = -1;
  for (unsigned retry = 0; retry < 16; ++retry) {
    snprintf(temporary, sizeof(temporary), ".network-controller-%ld-%u",
             static_cast<long>(getpid()), ++serial);
    fd = openat(dir, temporary,
                O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0 || errno != EEXIST)
      break;
  }
  if (fd < 0)
    return failure(error, "Cannot create network configuration temporary file");
  bool ok = true;
  size_t at = 0;
  while (at < bytes.size()) {
    ssize_t n = write(fd, bytes.c_str() + at, bytes.size() - at);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      ok = false;
      break;
    }
    at += n;
  }
  if (ok && (fchmod(fd, 0644) < 0 || fsync(fd) < 0))
    ok = false;
  int saved = errno;
  if (close(fd) < 0 && ok) {
    ok = false;
    saved = errno;
  }
  errno = saved;
  if (ok && renameat(dir, temporary, dir, name) < 0)
    ok = false;
  if (!ok) {
    saved = errno;
    unlinkat(dir, temporary, 0);
    errno = saved;
    return failure(error, "Cannot save network configuration");
  }
  if (fsync(dir) < 0)
    return failure(
        error, "Configuration replaced but directory synchronization failed");
  return true;
}
/** @brief Render one controller-owned, native networkd profile. */
bool network_file(const char *iface, const Config &c, Text &out, Text &error) {
  if (!ethernet_name(iface) || !valid_config(c, error)) return false;
  const char *dns_mode = c.dns == Dns::Custom ? "custom" :
                         c.dns == Dns::Cloudflare ? "cloudflare" : "automatic";
  char header[384];
  snprintf(header, sizeof(header),
           "# ReliefOS Network Controller\n# DNS policy: %s\n[Match]\nName=%s\n"
           "[Link]\nActivationPolicy=%s\nRequiredForOnline=no\n[Network]\n"
           "DHCP=%s\nIPv6AcceptRA=%s\nLinkLocalAddressing=%s\n",
           dns_mode, iface, c.mode == Mode::Disabled ? "always-down" : "up",
           c.mode == Mode::Dhcp ? "yes" : "no",
           c.mode == Mode::Disabled ? "no" : "yes",
           c.mode == Mode::Disabled ? "no" : "ipv6");
  if (!out.set(header)) return false;
  if (c.mode == Mode::Static) {
    char address[16], gateway[16], route[64];
    format_ip(c.address, address);
    snprintf(route, sizeof(route), "Address=%s/%u\n", address, c.prefix);
    if (!append(out, route)) return false;
    if (c.gateway) {
      format_ip(c.gateway, gateway);
      snprintf(route, sizeof(route), "Gateway=%s\n", gateway);
      if (!append(out, route)) return false;
    }
  }
  if (c.dns == Dns::Cloudflare && !append(out, "DNS=1.1.1.1 1.0.0.1\n"))
    return false;
  if (c.dns == Dns::Custom) {
    if (!append(out, "DNS=")) return false;
    for (unsigned n = 0; n < c.server_count; ++n) {
      char address[16];
      format_ip(c.servers[n], address);
      if ((n && !append(out, " ")) || !append(out, address)) return false;
    }
    if (!append(out, "\n")) return false;
  }
  return c.dns == Dns::Automatic ||
         append(out, "[DHCPv4]\nUseDNS=no\n[DHCPv6]\nUseDNS=no\n[IPv6AcceptRA]\nUseDNS=no\n");
}
} // namespace

int ConfigStore::profile_directory(Text &error) {
  if (!ethernet_name(interface_)) {
    errno = EINVAL;
    failure(error, "Invalid Ethernet interface");
    return -1;
  }
  return directory(directory_, error);
}
void ConfigStore::profile_names(char (&name)[64], char (&backup)[72]) const {
  snprintf(name, sizeof(name), "20-reliefos-%s.network", interface_);
  snprintf(backup, sizeof(backup), "%s.bak", name);
}

/** @brief Read an owned profile without silently replacing hand-edited directives. */
bool ConfigStore::decode(const Snapshot &snapshot, Config &out, Text &error) const {
  Config next{};
  if (!snapshot.exists) { out = next; return true; }
  auto unsupported = [&] {
    error.set("This .network file was changed outside Network Controller. Edit it directly or move it aside.");
    return false;
  };
  std::string_view contents(snapshot.bytes.c_str(), snapshot.bytes.size());
  if (contents.find("\nActivationPolicy=always-down\n") != contents.npos)
    next.mode = Mode::Disabled;
  else if (contents.find("\nDHCP=no\n") != contents.npos)
    next.mode = Mode::Static;
  auto value = [&](std::string_view key) -> std::string_view {
    auto pos = contents.find(key);
    if (pos == contents.npos) return {};
    pos += key.size();
    return contents.substr(pos, contents.find('\n', pos) - pos);
  };
  auto dns = value("\n# DNS policy: ");
  if (dns == "cloudflare") next.dns = Dns::Cloudflare;
  else if (dns == "custom") next.dns = Dns::Custom;
  else if (dns != "automatic") return unsupported();
  if (next.mode == Mode::Static) {
    auto address = value("\nAddress=");
    char ip[16];
    auto slash = address.find('/');
    int used = 0;
    if (slash == address.npos || address.size() - slash > 3 ||
        sscanf(address.data(), "%15[0-9.]/%2u%n", ip, &next.prefix, &used) != 2 ||
        static_cast<size_t>(used) != address.size() || !ipv4(ip, next.address))
      return unsupported();
    auto gateway = value("\nGateway=");
    if (!gateway.empty()) {
      Text word;
      if (!word.set(gateway.data(), gateway.size()) || !ipv4(word.c_str(), next.gateway))
        return unsupported();
    }
  }
  if (next.dns == Dns::Custom) {
    auto servers = value("\nDNS=");
    while (!servers.empty()) {
      auto space = servers.find(' ');
      auto ip = servers.substr(0, space);
      Text word;
      if (next.server_count >= 3 || !word.set(ip.data(), ip.size()) ||
          !ipv4(word.c_str(), next.servers[next.server_count]))
        return unsupported();
      ++next.server_count;
      if (space == servers.npos) break;
      servers.remove_prefix(space + 1);
    }
  }
  Text canonical;
  if (!network_file(interface_, next, canonical, error) || !(snapshot.bytes == canonical))
    return unsupported();
  out = next;
  return true;
}

bool ConfigStore::read(Snapshot &out, Text &error) {
  int dir = profile_directory(error);
  if (dir < 0)
    return false;
  char name[64], backup[72];
  profile_names(name, backup);
  bool ok = load(dir, name, out, error);
  close(dir);
  return ok;
}
bool ConfigStore::replace(const Snapshot &expected, const Snapshot *requested,
                          Text &error) {
  int dir = profile_directory(error);
  if (dir < 0)
    return false;
  char name[64], backup_name[72];
  profile_names(name, backup_name);
  int lock = openat(dir, ".network-controller.lock",
                    O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
  struct stat st{};
  bool ok = lock >= 0 && fstat(lock, &st) == 0 && safe(st) &&
            flock(lock, LOCK_EX | LOCK_NB) == 0;
  if (!ok) {
    if (lock >= 0)
      close(lock);
    close(dir);
    return failure(error, "Network configuration is locked or unsafe");
  }
  Snapshot current;
  ok = load(dir, name, current, error);
  if (ok && (current.exists != expected.exists ||
             !(current.bytes == expected.bytes))) {
    error.set(
        "Configuration changed outside this window. Reload it before saving.");
    ok = false;
  }
  Config current_config;
  if (ok && !decode(current, current_config, error)) ok = false;

  Snapshot backup;
  if (ok && !requested) {
    ok = load(dir, backup_name, backup, error);
    if (ok && !backup.exists) {
      error.set("No previous network configuration backup is available.");
      ok = false;
    }
    if (ok && backup.bytes == Absent) {
      backup.exists = false;
      backup.bytes.clear();
    } else if (ok) {
      Config backup_config;
      ok = decode(backup, backup_config, error);
    }
  }
  const Snapshot &next = requested ? *requested : backup;
  if (ok) {
    Text old_bytes;
    if (current.exists)
      old_bytes = current.bytes;
    else
      old_bytes.set(Absent);
    ok = atomic(dir, backup_name, old_bytes, error);
  }
  if (ok) {
    if (next.exists)
      ok = atomic(dir, name, next.bytes, error);
    else if (unlinkat(dir, name, 0) < 0 && errno != ENOENT)
      ok = failure(error, "Cannot restore absent network profile");
    else if (fsync(dir) < 0)
      ok = failure(error, "Cannot synchronize restored network profile");
  }
  flock(lock, LOCK_UN);
  close(lock);
  close(dir);
  return ok;
}
bool ConfigStore::save(const Snapshot &expected, const Text &bytes,
                       Text &error) {
  Config c;
  Text canonical;
  if (!parse_config(bytes, c, error) || !network_file(interface_, c, canonical, error))
    return false;
  Snapshot next;
  next.exists = true;
  next.bytes = canonical;
  return replace(expected, &next, error);
}
bool ConfigStore::restore(const Snapshot &expected, Text &error) {
  return replace(expected, nullptr, error);
}
} // namespace nc
