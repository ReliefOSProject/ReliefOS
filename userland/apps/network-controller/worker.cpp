#include "worker.h"
#include "wireless.h"
#include "config.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
namespace nc {
namespace {
volatile sig_atomic_t stopping;
void stop_signal(int) { stopping = 1; }
double seconds() {
  struct timespec t{};
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}
bool nonblock(int fd) {
  int f = fcntl(fd, F_GETFL);
  return f >= 0 && fcntl(fd, F_SETFL, f | O_NONBLOCK) >= 0;
}
bool reply(Kind kind, unsigned id, const char *bytes, size_t size) {
  Packet p;
  p.kind = kind;
  p.id = id;
  Text frame;
  if (!p.body.set(bytes, size) || !encode_packet(p, frame))
    return false;
  size_t at = 0;
  double deadline = seconds() + 10;
  while (at < frame.size() && !stopping) {
    ssize_t n = write(STDOUT_FILENO, frame.c_str() + at, frame.size() - at);
    if (n > 0) {
      at += n;
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      struct pollfd f{STDOUT_FILENO, POLLOUT, 0};
      poll(&f, 1, 100);
      if (seconds() < deadline)
        continue;
    }
    return false;
  }
  return at == frame.size();
}
bool output(unsigned id, const char *s) {
  return reply(Kind::Output, id, s, strlen(s));
}
bool done(unsigned id, int code) {
  char s[32];
  snprintf(s, sizeof(s), "%d", code);
  return reply(Kind::Done, id, s, strlen(s));
}
bool get_input(Text &input, bool &eof) {
  char b[8192];
  ssize_t n = read(STDIN_FILENO, b, sizeof(b));
  if (n > 0) {
    bool ok = input.size() + n <= MaxPayload + 16 && append(input, b, n);
    erase_bytes(b, n);
    return ok;
  }
  if (!n || (n < 0 && errno == EIO)) {
    eof = true;
    return true;
  }
  return n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK);
}
int tcp_probe(const Request &);
/** @brief Run a command, TCP probe or nl80211 operation in a cancellable worker child.
 * @param r Validated operation. @param id Protocol request identity.
 * @param input Accumulated controller packets. @param quit Receives disconnect or quit state.
 * @param reconfigure Replace the saved configuration command with networkd reconfiguration.
 * @return Child exit status or a protocol, launch or timeout error.
 */
int run(const Request &r, unsigned id, Text &input, bool &quit,
        bool reconfigure = false) {
  Array<Text> args;
  Text error;
  bool wireless = r.op >= Op::WifiStatus && r.op <= Op::WifiDisconnect;
  if (r.op != Op::Tcp && !wireless && !command(r, args, error)) {
    output(id, error.c_str());
    return 126;
  }
  int pipefd[2];
  if (pipe2(pipefd, O_CLOEXEC) < 0) {
    output(id, "Cannot create command output pipe.\n");
    return 125;
  }
  char *argv[16];
  if (args.size() >= 16) {
    close(pipefd[0]);
    close(pipefd[1]);
    return 126;
  }
  for (size_t n = 0; n < args.size(); ++n)
    argv[n] = const_cast<char *>(args[n].c_str());
  argv[args.size()] = nullptr;
  if (reconfigure) {
    argv[1] = const_cast<char *>("reconfigure");
    argv[2] = const_cast<char *>("--");
    argv[3] = const_cast<char *>(r.a.empty() ? "eth0" : r.a.c_str());
    argv[4] = nullptr;
  }
  pid_t child = fork();
  if (!child) {
    setpgid(0, 0);
    signal(SIGTERM, SIG_DFL);
    signal(SIGHUP, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    close(pipefd[0]);
    dup2(pipefd[1], 1);
    dup2(pipefd[1], 2);
    close(pipefd[1]);
    int nullfd = open("/dev/null", O_RDONLY);
    if (nullfd < 0 || dup2(nullfd, 0) < 0)
      _exit(125);
    if (nullfd > 2)
      close(nullfd);
    if (r.op == Op::Tcp)
      _exit(tcp_probe(r));
    if (wireless)
      _exit(wireless_run(r));
    execv(argv[0], argv);
    dprintf(2, "Cannot execute %s: %s\n", argv[0], strerror(errno));
    _exit(127);
  }
  close(pipefd[1]);
  if (child < 0) {
    close(pipefd[0]);
    return 125;
  }
  setpgid(child, child);
  nonblock(pipefd[0]);
  bool ended = false, eof = false, canceled = false, timed_out = false;
  int status = 0;
  double start = seconds(), killed = 0, exited = 0;
  unsigned timeout = 20;
  if (r.op == Op::WifiScan) timeout = 30;
  if (r.op == Op::WifiConnect) timeout = 75;
  if (r.op == Op::Apply || r.op == Op::Renew) timeout = 60;
  while (!ended || !eof) {
    if (stopping ||
        seconds() - start > timeout ||
        quit) {
      timed_out = !stopping && !quit;
      canceled = true;
    }
    if (canceled && !killed) {
      kill(-child, SIGTERM);
      killed = seconds();
    }
    if (killed && seconds() - killed > 2)
      kill(-child, SIGKILL);
    struct pollfd f[2] = {{STDIN_FILENO, POLLIN, 0}, {pipefd[0], POLLIN, 0}};
    poll(f, 2, 50);
    if (f[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      bool closed = false;
      if (!get_input(input, closed) || closed) {
        quit = true;
        canceled = true;
      }
      Packet p;
      int parsed;
      while ((parsed = take_packet(input, p)) == 1) {
        Request request;
        if (p.kind != Kind::Request || !decode_request(p.body, request)) {
          quit = true;
          canceled = true;
          break;
        }
        if (request.op == Op::Cancel)
          canceled = true;
        else if (request.op == Op::Quit) {
          quit = true;
          canceled = true;
        } else {
          output(p.id, "Another operation is running.\n");
          done(p.id, 125);
        }
      }
      if (parsed < 0) {
        quit = true;
        canceled = true;
      }
    }
    // A per-iteration budget ensures noisy services cannot starve cancellation.
    for (size_t budget = 0; budget < 65536 && !eof;) {
      char b[4096];
      ssize_t n = read(pipefd[0], b, sizeof(b));
      if (n > 0) {
        budget += n;
        if (!quit && !reply(Kind::Output, id, b, n)) {
          quit = true;
          canceled = true;
        }
      } else if (!n)
        eof = true;
      else if (errno == EINTR)
        continue;
      else {
        if (errno != EAGAIN && errno != EWOULDBLOCK)
          eof = true;
        break;
      }
    }
    if (!ended) {
      pid_t got = waitpid(child, &status, WNOHANG);
      if (got == child || (got < 0 && errno == ECHILD)) {
        ended = true;
        exited = seconds();
      }
    }
    // A daemon inheriting output must not keep the GUI operation open
    // indefinitely.
    if (ended && !eof && seconds() - exited > 1) {
      eof = true;
    }
  }
  close(pipefd[0]);
  if (timed_out)
    output(id, "\nOperation timed out. Check service state "
               "before retrying.\n");
  else if (canceled && !quit)
    output(id, "\nOperation canceled. Check service state before retrying.\n");
  if (canceled)
    return timed_out ? 124 : 130;
  return WIFEXITED(status) ? WEXITSTATUS(status)
                           : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}
bool read_text(const char *path, Text &text, size_t limit, bool tail = false) {
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0)
    return false;
  struct stat st;
  bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
  if (ok && tail && st.st_size > static_cast<off_t>(limit))
    ok = lseek(fd, st.st_size - limit, SEEK_SET) >= 0;
  text.clear();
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
    if (text.size() + n > limit || memchr(b, 0, n) || !append(text, b, n)) {
      ok = false;
      break;
    }
  }
  close(fd);
  return ok;
}

int tcp_probe(const Request &r) {
  struct addrinfo hint{}, *list = nullptr;
  hint.ai_family = AF_INET;
  hint.ai_socktype = SOCK_STREAM;
  double begin = seconds();
  int result = getaddrinfo(r.a.c_str(), r.b.c_str(), &hint, &list);
  if (result) {
    dprintf(1, "DNS lookup failed: %s\n", gai_strerror(result));
    return 1;
  }
  int code = 1;
  unsigned tried = 0;
  for (auto ai = list; ai && tried++ < 8; ai = ai->ai_next) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
      continue;
    char ip[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET,
              &reinterpret_cast<struct sockaddr_in *>(ai->ai_addr)->sin_addr,
              ip, sizeof(ip));
    dprintf(1, "Connecting to %s (%s):%s ...\n", r.a.c_str(), ip, r.b.c_str());
    int ret = connect(fd, ai->ai_addr, ai->ai_addrlen),
        error = ret < 0 ? errno : 0;
    if (ret < 0 && error == EINPROGRESS) {
      struct pollfd p{fd, POLLOUT, 0};
      ret = poll(&p, 1, 5000);
      if (ret > 0) {
        socklen_t length = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0)
          error = errno;
      } else
        error = ret == 0 ? ETIMEDOUT : errno;
    }
    if (!error) {
      dprintf(1, "TCP connection succeeded in %.1f ms.\n",
              (seconds() - begin) * 1000);
      code = 0;
      close(fd);
      break;
    }
    dprintf(1, "TCP connection failed: %s\n", strerror(error));
    close(fd);
  }
  freeaddrinfo(list);
  return code;
}
/** @brief Serialize actual interfaces, counters and nl80211 station identity.
 * @param out Writable bounded protocol response. @return True on a complete snapshot.
 */
bool snapshot(Text &out) {
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return false;
  struct ifreq entries[64]{};
  struct ifconf conf{};
  conf.ifc_len = sizeof(entries);
  conf.ifc_req = entries;
  if (ioctl(fd, SIOCGIFCONF, &conf) < 0) {
    close(fd);
    return false;
  }
  Array<Interface> interfaces;
  size_t count = conf.ifc_len / sizeof(struct ifreq);
  if (count > 64)
    count = 64;
  // /proc/net/dev enumerates even unconfigured devices and sparse indices.
  Text devices;
  if (read_text("/proc/net/dev", devices, 65536)) {
    const char *line = devices.c_str();
    while (line && *line && count < 64) {
      const char *end = strchr(line, '\n');
      if (!end)
        end = line + strlen(line);
      const char *name = line;
      while (name < end && (*name == ' ' || *name == '\t'))
        ++name;
      const char *colon = static_cast<const char *>(memchr(name, ':', end - name));
      size_t length = colon ? static_cast<size_t>(colon - name) : 0;
      while (length && (name[length - 1] == ' ' || name[length - 1] == '\t'))
        --length;
      if (length && length < IFNAMSIZ) {
        struct ifreq candidate{};
        memcpy(candidate.ifr_name, name, length);
        if (interface_name(candidate.ifr_name) &&
            ioctl(fd, SIOCGIFINDEX, &candidate) == 0) {
          bool duplicate = false;
          for (size_t n = 0; n < count; ++n)
            if (!strncmp(entries[n].ifr_name, candidate.ifr_name, IFNAMSIZ))
              duplicate = true;
          if (!duplicate)
            entries[count++] = candidate;
        }
      }
      line = *end ? end + 1 : nullptr;
    }
  } else {
    // Some host fixtures lack procfs; retain the standard bounded fallback.
    for (int index = 1; index <= 64 && count < 64; ++index) {
      struct ifreq candidate{};
      candidate.ifr_ifindex = index;
      if (ioctl(fd, SIOCGIFNAME, &candidate) < 0)
        continue;
      candidate.ifr_name[IFNAMSIZ - 1] = 0;
      if (!interface_name(candidate.ifr_name))
        continue;
      bool duplicate = false;
      for (size_t n = 0; n < count; ++n)
        if (!strncmp(entries[n].ifr_name, candidate.ifr_name, IFNAMSIZ))
          duplicate = true;
      if (!duplicate)
        entries[count++] = candidate;
    }
  }
  for (size_t n = 0; n < count; ++n) {
    entries[n].ifr_name[IFNAMSIZ - 1] = 0;
    if (!interface_name(entries[n].ifr_name))
      continue;
    bool duplicate = false;
    for (size_t j = 0; j < interfaces.size(); ++j)
      if (interfaces[j].name == entries[n].ifr_name)
        duplicate = true;
    if (duplicate)
      continue;
    Interface i;
    struct ifreq r{};
    strcpy(r.ifr_name, entries[n].ifr_name);
    if (!i.name.set(r.ifr_name)) {
      close(fd);
      return false;
    }
    char b[64];
    if (!ioctl(fd, SIOCGIFFLAGS, &r))
      i.flags = static_cast<unsigned short>(r.ifr_flags);
    if (!ioctl(fd, SIOCGIFMTU, &r))
      i.mtu = r.ifr_mtu;
    if (!ioctl(fd, SIOCGIFADDR, &r)) {
      char ip[16];
      format_ip(ntohl(reinterpret_cast<struct sockaddr_in *>(&r.ifr_addr)
                          ->sin_addr.s_addr),
                ip);
      i.address.set(ip);
    } else
      i.address.set("0.0.0.0");
    if (!ioctl(fd, SIOCGIFNETMASK, &r)) {
      char ip[16];
      format_ip(ntohl(reinterpret_cast<struct sockaddr_in *>(&r.ifr_netmask)
                          ->sin_addr.s_addr),
                ip);
      i.mask.set(ip);
    } else
      i.mask.set("0.0.0.0");
    if (!ioctl(fd, SIOCGIFHWADDR, &r)) {
      auto m = reinterpret_cast<unsigned char *>(r.ifr_hwaddr.sa_data);
      snprintf(b, sizeof(b), "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2],
               m[3], m[4], m[5]);
      i.mac.set(b);
    } else
      i.mac.set("-");
    i.wireless = wireless_interface(i.name.c_str());
    if (!interfaces.push(i)) {
      close(fd);
      return false;
    }
  }
  close(fd);
  Text bytes;
  if (read_text("/proc/net/dev", bytes, 65536))
    parse_counters(bytes.c_str(), interfaces);
  out.clear();
  char b[512];
  for (size_t n = 0; n < interfaces.size(); ++n) {
    const auto &i = interfaces[n];
    snprintf(
        b, sizeof(b),
        "I\t%s\t%s\t%s\t%s\t%u\t%u\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%u\t%u\n",
        i.name.c_str(), i.address.c_str(), i.mask.c_str(), i.mac.c_str(),
        i.flags, i.mtu, static_cast<unsigned long long>(i.rx),
        static_cast<unsigned long long>(i.tx),
        static_cast<unsigned long long>(i.rx_packets),
        static_cast<unsigned long long>(i.tx_packets),
        static_cast<unsigned long long>(i.rx_errors),
        static_cast<unsigned long long>(i.tx_errors), i.counters ? 1u : 0u,
        i.wireless ? 1u : 0u);
    if (!append(out, b))
      return false;
  }
  if (read_text("/proc/net/route", bytes, 65536)) {
    const char *s = bytes.c_str();
    while (s && *s) {
      char name[16];
      unsigned dst, gw, flags;
      if (sscanf(s, "%15s %x %x %x", name, &dst, &gw, &flags) == 4 &&
          !dst && (flags & 2) && interface_name(name)) {
        char ip[16];
        format_ip(ntohl(gw), ip);
        snprintf(b, sizeof(b), "G\t%s\t%s\n", name, ip);
        if (!append(out, b))
          return false;
      }
      s = strchr(s, '\n');
      if (s)
        ++s;
    }
  }
  if (read_text("/run/systemd/resolve/resolv.conf", bytes, 16384) ||
      read_text("/etc/resolv.conf", bytes, 16384)) {
    const char *s = bytes.c_str();
    while (s && *s) {
      char word[64], value[64];
      struct in6_addr address;
      if (sscanf(s, "%63s %63s", word, value) == 2 &&
          !strcmp(word, "nameserver") &&
          (inet_pton(AF_INET, value, &address) == 1 || inet_pton(AF_INET6, value, &address) == 1)) {
        snprintf(b, sizeof(b), "D\t%s\n", value);
        if (!append(out, b))
          return false;
      }
      s = strchr(s, '\n');
      if (s)
        ++s;
    }
  }
  return true;
}
int view(const Request &r, unsigned id, Text &input, bool &quit) {
  if (r.a == "lease" || r.a == "log" || r.a == "resolver")
    return run(r, id, input, quit);
  Text bytes;
  const char *path = r.a == "routes" ? "/proc/net/route" :
                     r.a == "arp" ? "/proc/net/arp" : "/proc/net/tcp";
  if (r.a == "report") {
    output(id, "Network Controller diagnostics\n\nAdapters (live ioctl and "
               "counters):\n");
    if (snapshot(bytes))
      output(id, bytes.c_str());
    Request detail;
    detail.op = Op::View;
    detail.a.set("routes");
    view(detail, id, input, quit);
    detail.a.set("connections");
    view(detail, id, input, quit);
    const char *paths[] = {"/proc/net/route", "/proc/net/arp", "/run/systemd/resolve/resolv.conf"};
    for (auto p : paths) {
      output(id, "\n");
      output(id, p);
      output(id, "\n");
      if (read_text(p, bytes, 65536, true))
        output(id, bytes.c_str());
      else
        output(id, "Not available.\n");
    }
    return 0;
  }
  if (!read_text(path, bytes, 131072, true)) {
    output(id, "Requested network information is absent or cannot be read.\n");
    return 1;
  }
  output(id, bytes.c_str());
  return 0;
}
bool present_ethernet(const char *name) {
  if (!ethernet_name(name))
    return false;
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return false;
  struct ifreq request{};
  snprintf(request.ifr_name, sizeof(request.ifr_name), "%s", name);
  bool found = ioctl(fd, SIOCGIFINDEX, &request) == 0;
  close(fd);
  return found;
}
/** @brief Dispatch one validated network configuration, wireless or diagnostic operation.
 * @param r Validated request. @param id Protocol identity.
 * @param input Incoming controller packets. @param quit Receives shutdown state.
 * @return Operation exit status.
 */
int dispatch(const Request &r, unsigned id, Text &input, bool &quit) {
  Text text, error;
  const Text &field = (r.op == Op::WriteConfig || r.op == Op::RestoreConfig)
                          ? r.d : r.a;
  const char *iface = field.empty() ? "eth0" : field.c_str();
  if ((r.op == Op::ReadConfig || r.op == Op::WriteConfig ||
       r.op == Op::RestoreConfig || r.op == Op::Apply || r.op == Op::Renew) &&
      !present_ethernet(iface)) {
    output(id, "The selected Ethernet interface is no longer present.\n");
    return 1;
  }
  ConfigStore store("/etc/systemd/network", iface);
  Snapshot state;
  switch (r.op) {
  case Op::Snapshot:
    if (!snapshot(text)) {
      output(id, "Cannot query network interfaces.\n");
      return 1;
    }
    return reply(Kind::Output, id, text.c_str(), text.size()) ? 0 : 1;
  case Op::ReadConfig:
    if (!store.read(state, error)) {
      output(id, error.c_str());
      return 1;
    }
    {
      Config c;
      if (!store.decode(state, c, error)) {
        output(id, error.c_str());
        return 1;
      }
      if (!encode_profile(state.exists, state.bytes, c, text))
        return 1;
      return reply(Kind::Output, id, text.c_str(), text.size()) ? 0 : 1;
    }
  case Op::WriteConfig:
  case Op::RestoreConfig: {
    state.exists = r.c == "1";
    state.bytes = r.b;
    bool ok = r.op == Op::WriteConfig ? store.save(state, r.a, error)
                                      : store.restore(state, error);
    output(id, ok ? "Network configuration saved. Apply it to update the "
                    "running network.\n"
                  : error.c_str());
    return ok ? 0 : 1;
  }
  case Op::Apply:
  case Op::Renew: {
    if (!store.read(state, error)) {
      output(id, error.c_str());
      return 1;
    }
    Config c;
    if (!store.decode(state, c, error)) {
      output(id, error.c_str());
      return 1;
    }
    if (r.op == Op::Renew && c.mode != Mode::Dhcp) {
      output(id, "DHCP renewal requires DHCP mode.\n");
      return 1;
    }
    int result = run(r, id, input, quit);
    if (result == 0 && r.op == Op::Apply && !quit)
      result = run(r, id, input, quit, true);
    return result;
  }
  case Op::View:
    return view(r, id, input, quit);
  case Op::Ping:
  case Op::DnsQuery:
  case Op::Tcp:
  case Op::WifiStatus:
  case Op::WifiScan:
  case Op::WifiConnect:
  case Op::WifiDisconnect:
    return run(r, id, input, quit);
  case Op::Cancel:
    return 0;
  case Op::Quit:
    quit = true;
    return 0;
  }
  return 126;
}
} // namespace
int worker_main(bool observe_only) {
  if (!observe_only && geteuid() != 0) {
    fputs("Root authentication required.\n", stderr);
    return 126;
  }
  clearenv();
  setenv("PATH", "/usr/bin", 1);
  setenv("LC_ALL", "C", 1);
  setenv("SYSTEMD_COLORS", "0", 1);
  setenv("HOME", "/root", 1);
  chdir("/");
  umask(022);
  signal(SIGPIPE, SIG_IGN);
  signal(SIGTERM, stop_signal);
  signal(SIGHUP, stop_signal);
  if (!nonblock(0) || !nonblock(1) || !reply(Kind::Ready, 0, "", 0))
    return 125;
  Text input;
  bool quit = false;
  while (!quit && !stopping) {
    Packet p;
    int ready = take_packet(input, p);
    if (ready < 0)
      break;
    if (!ready) {
      struct pollfd f{0, POLLIN, 0};
      if (poll(&f, 1, 100) < 0 && errno != EINTR)
        break;
      if (f.revents) {
        bool eof = false;
        if (!get_input(input, eof) || eof)
          break;
      }
      continue;
    }
    Request r;
    if (p.kind != Kind::Request || !decode_request(p.body, r)) {
      output(p.id, "Invalid request rejected.\n");
      done(p.id, 126);
      continue;
    }
    int code;
    if (observe_only && r.op != Op::Snapshot && r.op != Op::WifiStatus && r.op != Op::Quit) {
      output(p.id, "This network worker only reads Wi-Fi status.\n");
      code = 126;
    } else code = dispatch(r, p.id, input, quit);
    if (!quit && !done(p.id, code))
      break;
  }
  return 0;
}
} // namespace nc
