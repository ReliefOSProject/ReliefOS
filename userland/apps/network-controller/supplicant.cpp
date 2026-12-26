/* SPDX-License-Identifier: Apache-2.0 */
#include "supplicant.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace nc {
namespace {
volatile sig_atomic_t cancelled;

/** @brief Record cancellation so the worker can roll back an authentication attempt.
 * @param signal Received termination signal.
 */
void cancel(int signal) { cancelled = signal; }

/** @brief Keep termination cancellable while a temporary network profile exists. */
class Cancellation {
  struct sigaction term_{}, hup_{};
public:
  /** @brief Install handlers in the isolated wireless worker child. */
  Cancellation() {
    cancelled = 0;
    struct sigaction action{};
    action.sa_handler = cancel;
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, &term_);
    sigaction(SIGHUP, &action, &hup_);
  }
  /** @brief Restore the previous dispositions after all rollback commands finish. */
  ~Cancellation() {
    sigaction(SIGTERM, &term_, nullptr);
    sigaction(SIGHUP, &hup_, nullptr);
  }
};

/** @brief Read the operation clock. @return Monotonic milliseconds. */
uint64_t milliseconds() {
  timespec now{};
  clock_gettime(CLOCK_MONOTONIC, &now);
  return uint64_t(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

/** @brief Parse one decimal network identifier without trailing data.
 * @param text Decimal string. @param result Writable identifier. @return Validity.
 */
bool network_id(const char *text, unsigned &result) {
  if (!text || !*text) return false;
  char *end;
  errno = 0;
  unsigned long value = strtoul(text, &end, 10);
  if (errno || end == text || (*end && strcmp(end, "\n")) || value > INT_MAX ||
      strspn(text, "0123456789") != size_t(end - text)) return false;
  result = static_cast<unsigned>(value);
  return true;
}

/** @brief Match an entire STATUS field without accepting embedded or partial keys.
 * @param status Newline-delimited response. @param key Field name.
 * @param value Expected complete value. @return True for an exact field.
 */
bool status_field(const Text &status, const char *key, const char *value) {
  const char *line = status.c_str();
  size_t key_size = strlen(key), value_size = strlen(value);
  while (*line) {
    const char *end = strchr(line, '\n');
    if (!end) end = line + strlen(line);
    if (size_t(end - line) == key_size + 1 + value_size &&
        !memcmp(line, key, key_size) && line[key_size] == '=' &&
        !strncasecmp(line + key_size + 1, value, value_size)) return true;
    line = *end ? end + 1 : end;
  }
  return false;
}

/** @brief Own private datagram clients and a reversible supplicant selection. */
class Control {
  char remote_[sizeof(sockaddr_un::sun_path)]{};
  char local_[sizeof(sockaddr_un::sun_path)]{};
  int command_ = -1, events_ = -1, candidate_ = -1, previous_ = -1;
  int lock_ = -1;
  bool selected_ = false;
  uint64_t cleanup_deadline_ = 0;
  Array<unsigned> enabled_, owned_;

  /** @brief Bind and connect a private client socket.
   * @param name Leaf in the private client directory. @return Descriptor or -1.
   */
  int endpoint(const char *name) {
    sockaddr_un local{}, remote{};
    local.sun_family = remote.sun_family = AF_UNIX;
    int length = snprintf(local.sun_path, sizeof(local.sun_path), "%s/%s", local_, name);
    if (length < 0 || size_t(length) >= sizeof(local.sun_path)) { errno = ENAMETOOLONG; return -1; }
    memcpy(remote.sun_path, remote_, strlen(remote_) + 1);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    unlink(local.sun_path);
    if (bind(fd, reinterpret_cast<sockaddr *>(&local), sizeof(local)) ||
        connect(fd, reinterpret_cast<sockaddr *>(&remote), sizeof(remote))) {
      int saved = errno;
      close(fd);
      unlink(local.sun_path);
      errno = saved;
      return -1;
    }
    return fd;
  }

  /** @brief Receive one complete control datagram before the supplied deadline.
   * @param fd Connected client. @param reply Replaced response.
   * @param deadline Monotonic deadline. @param cleanup Permit bounded rollback after cancellation.
   * @return True for a complete nonempty text datagram.
   */
  bool receive(int fd, Text &reply, uint64_t deadline, bool cleanup = false) {
    while (cleanup || !cancelled) {
      uint64_t now = milliseconds();
      if (now >= deadline) { errno = ETIMEDOUT; return false; }
      pollfd state{fd, POLLIN, 0};
      int ready = poll(&state, 1, int(deadline - now));
      if (ready < 0 && errno == EINTR) continue;
      if (ready <= 0) { if (!ready) errno = ETIMEDOUT; return false; }
      char buffer[16384];
      ssize_t count = recv(fd, buffer, sizeof(buffer), MSG_TRUNC);
      if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
      if (count <= 0 || count > ssize_t(sizeof(buffer)) || memchr(buffer, 0, count)) {
        if (count >= 0) errno = EPROTO;
        return false;
      }
      bool ok = reply.set(buffer, count);
      erase_bytes(buffer, count);
      if (!ok) errno = ENOMEM;
      return ok;
    }
    errno = ECANCELED;
    return false;
  }

  /** @brief Exchange one request, invalidating a socket with an ambiguous response.
   * @param command Complete command without a trailing newline. @param reply Replaced response.
   * @param cleanup Use a short bounded rollback deadline. @return Complete response received.
   */
  bool request(const char *command, Text &reply, bool cleanup = false) {
    uint64_t deadline = milliseconds() + 3000;
    if (cleanup) {
      if (!cleanup_deadline_) cleanup_deadline_ = milliseconds() + 750;
      if (milliseconds() >= cleanup_deadline_) { errno = ETIMEDOUT; return false; }
      deadline = milliseconds() + 150;
      if (deadline > cleanup_deadline_) deadline = cleanup_deadline_;
    }
    if (command_ < 0 && cleanup) command_ = endpoint("command");
    if (command_ < 0) { errno = ENOTCONN; return false; }
    if ((!cleanup && cancelled) || send(command_, command, strlen(command), MSG_NOSIGNAL) != ssize_t(strlen(command)) ||
        !receive(command_, reply, deadline, cleanup)) {
      int saved = cancelled && !cleanup ? ECANCELED : errno;
      close(command_);
      command_ = -1;
      errno = saved;
      return false;
    }
    return true;
  }

  /** @brief Require a successful command ACK without exposing rejected command contents.
   * @param command Trusted command buffer. @param cleanup Bounded rollback operation.
   * @return True for an exact OK reply.
   */
  bool ok(const char *command, bool cleanup = false) {
    Text reply;
    if (!request(command, reply, cleanup)) return false;
    if (!(reply == "OK\n")) { errno = EIO; return false; }
    return true;
  }

  /** @brief Set one candidate field with bounded formatting and erased command storage.
   * @param field Trusted field name. @param value Complete configuration value.
   * @return True after the daemon accepts the value.
   */
  bool set(const char *field, const char *value) {
    char command[1024];
    int length = snprintf(command, sizeof(command), "SET_NETWORK %d %s %s", candidate_, field, value);
    bool valid = length >= 0 && size_t(length) < sizeof(command);
    bool result = valid && ok(command);
    erase_bytes(command, sizeof(command));
    if (!valid) errno = EOVERFLOW;
    return result;
  }

  /** @brief Snapshot enabled networks and identify profiles owned by this selector.
   * @return True after a complete bounded LIST_NETWORKS and ownership query.
   */
  bool remember() {
    Text reply;
    if (!request("LIST_NETWORKS", reply)) return false;
    const char *line = strchr(reply.c_str(), '\n');
    if (!line) { errno = EPROTO; return false; }
    unsigned records = 0;
    while (*++line) {
      const char *end = strchr(line, '\n');
      const char *first = strchr(line, '\t');
      if (!end || !first || first >= end || ++records > 256) { errno = EPROTO; return false; }
      Text number;
      unsigned id;
      if (!number.set(line, first - line) || !network_id(number.c_str(), id)) { errno = EPROTO; return false; }
      const char *flags = first;
      for (unsigned n = 0; n < 2; ++n) {
        flags = static_cast<const char *>(memchr(flags + 1, '\t', end - flags - 1));
        if (!flags) { errno = EPROTO; return false; }
      }
      Text state;
      if (!state.set(flags + 1, end - flags - 1)) { errno = ENOMEM; return false; }
      if (!strstr(state.c_str(), "[DISABLED]") && !enabled_.push(id)) { errno = ENOMEM; return false; }
      if (strstr(state.c_str(), "[CURRENT]")) previous_ = int(id);
      char command[64];
      snprintf(command, sizeof(command), "GET_NETWORK %u id_str", id);
      Text owner;
      if (!request(command, owner)) return false;
      if (owner == "\"reliefos-wifi\"" && !owned_.push(id)) { errno = ENOMEM; return false; }
      line = end;
    }
    return true;
  }

  /** @brief Restore previously enabled profiles without triggering a new selection. */
  void restore_enabled() {
    char command[64];
    for (size_t n = 0; n < enabled_.size(); ++n) {
      snprintf(command, sizeof(command), "ENABLE_NETWORK %u no-connect", enabled_[n]);
      if (!ok(command, true)) break;
    }
  }

  /** @brief Remove the uncommitted candidate and restore the preceding selection. */
  void rollback() {
    if (candidate_ < 0) return;
    char command[64];
    snprintf(command, sizeof(command), "REMOVE_NETWORK %d", candidate_);
    if (!ok(command, true)) return;
    if (selected_) {
      if (previous_ >= 0) {
        snprintf(command, sizeof(command), "SELECT_NETWORK %d", previous_);
        ok(command, true);
      }
      restore_enabled();
    }
  }

public:
  /** @brief Roll back failed authentication and release only this client's socket paths. */
  ~Control() {
    rollback();
    if (command_ >= 0) close(command_);
    if (events_ >= 0) close(events_);
    if (*local_) {
      char path[sizeof(sockaddr_un::sun_path)];
      const char *leaves[] = {"command", "events"};
      for (const char *leaf : leaves) {
        int length = snprintf(path, sizeof(path), "%s/%s", local_, leaf);
        if (length > 0 && size_t(length) < sizeof(path)) unlink(path);
      }
      rmdir(local_);
    }
    if (lock_ >= 0) close(lock_);
  }

  /** @brief Lock the interface transaction and connect private station clients.
   * @param interface Validated station name. @param controls Control directory.
   * @param temporary Trusted private-client and lock parent.
   * @return Connected command and monitor sockets, or errno including EBUSY.
   * Holds a nonblocking flock until rollback and socket cleanup finish. The
   * empty lock inode remains in place so concurrent selectors share its identity.
   */
  bool open(const char *interface, const char *controls, const char *temporary) {
    int length = snprintf(remote_, sizeof(remote_), "%s/%s", controls, interface);
    if (length < 0 || size_t(length) >= sizeof(remote_)) { errno = ENAMETOOLONG; return false; }
    struct stat state{};
    if (lstat(remote_, &state)) return false;
    if (!S_ISSOCK(state.st_mode) || state.st_uid != geteuid()) { errno = EACCES; return false; }
    char lock_path[PATH_MAX];
    length = snprintf(lock_path, sizeof(lock_path), "%s/.nc-wifi-%s.lock", temporary, interface);
    if (length < 0 || size_t(length) >= sizeof(lock_path)) { errno = ENAMETOOLONG; return false; }
    lock_ = ::open(lock_path, O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (lock_ < 0 || fstat(lock_, &state)) return false;
    if (!S_ISREG(state.st_mode) || state.st_uid != geteuid() ||
        state.st_nlink != 1 || (state.st_mode & 0077)) { errno = EACCES; return false; }
    if (flock(lock_, LOCK_EX | LOCK_NB)) {
      if (errno == EWOULDBLOCK) errno = EBUSY;
      return false;
    }
    length = snprintf(local_, sizeof(local_), "%s/nc-wifi-XXXXXX", temporary);
    if (length < 0 || size_t(length) + sizeof("/command") > sizeof(local_)) {
      *local_ = 0; errno = ENAMETOOLONG; return false;
    }
    if (!mkdtemp(local_)) { *local_ = 0; return false; }
    command_ = endpoint("command");
    events_ = endpoint("events");
    if (command_ < 0 || events_ < 0) return false;
    Text reply;
    if (!request("PING", reply)) return false;
    if (!(reply == "PONG\n")) { errno = EPROTO; return false; }
    return true;
  }

  /** @brief Select a reversible, explicitly secured candidate and wait for authentication.
   * @param desired Exact BSS and security. @return True for authenticated completion.
   */
  bool authenticate(const Request &desired) {
    if (!remember()) return false;
    Text reply;
    unsigned id;
    if (!request("ADD_NETWORK", reply) || !network_id(reply.c_str(), id)) return false;
    candidate_ = int(id);
    if (!set("ssid", desired.b.c_str()) || !set("bssid", desired.c.c_str()) ||
        !set("scan_freq", desired.d.c_str()) || !set("id_str", "\"reliefos-wifi\"")) return false;
    bool sae = desired.security == WirelessSecurity::Wpa3Sae;
    if (desired.security == WirelessSecurity::Open) {
      if (!set("key_mgmt", "NONE")) return false;
    } else {
      if (!set("proto", "RSN") || !set("pairwise", "CCMP") || !set("group", "CCMP") ||
          !set("key_mgmt", sae ? "SAE" : "WPA-PSK") || !set("ieee80211w", sae ? "2" : "1")) return false;
      char credential[2 * MaxWifiPassword + 3]{};
      if (sae) {
        for (size_t n = 0; n < desired.password.size(); ++n)
          snprintf(credential + 2 * n, 3, "%02x", static_cast<unsigned char>(desired.password.c_str()[n]));
      } else if (desired.password.size() == 64) {
        memcpy(credential, desired.password.c_str(), 65);
      } else {
        snprintf(credential, sizeof(credential), "\"%s\"", desired.password.c_str());
      }
      bool accepted = set(sae ? "sae_password" : "psk", credential);
      erase_bytes(credential, sizeof(credential));
      if (!accepted) return false;
    }
    if (send(events_, "ATTACH", 6, MSG_NOSIGNAL) != 6 ||
        !receive(events_, reply, milliseconds() + 3000) || !(reply == "OK\n")) return false;
    char command[64], expected[24];
    snprintf(command, sizeof(command), "SELECT_NETWORK %d", candidate_);
    snprintf(expected, sizeof(expected), "%d", candidate_);
    selected_ = true;
    if (!ok(command)) return false;
    uint64_t deadline = milliseconds() + 45000;
    while (!cancelled && milliseconds() < deadline) {
      if (!request("STATUS", reply)) return false;
      if (status_field(reply, "wpa_state", "COMPLETED") && status_field(reply, "id", expected) &&
          status_field(reply, "bssid", desired.c.c_str())) {
        restore_enabled();
        for (size_t n = 0; n < owned_.size(); ++n) {
          snprintf(command, sizeof(command), "REMOVE_NETWORK %u", owned_[n]);
          ok(command, true);
        }
        candidate_ = -1;
        return true;
      }
      uint64_t next = milliseconds() + 200;
      if (!receive(events_, reply, next)) {
        if (errno == ETIMEDOUT) continue;
        return false;
      }
      const char *event = reply.c_str();
      if (strstr(event, "CTRL-EVENT-TERMINATING")) { errno = ECONNRESET; return false; }
      if (strstr(event, "CTRL-EVENT-SSID-TEMP-DISABLED")) {
        const char *field = strstr(event, " id=");
        if (field && strtol(field + 4, nullptr, 10) == candidate_ &&
            (strstr(event, "reason=WRONG_KEY") || strstr(event, "reason=AUTH_FAILED"))) {
          errno = EACCES;
          return false;
        }
      }
    }
    errno = cancelled ? ECANCELED : ETIMEDOUT;
    return false;
  }

  /** @brief Request an intentional disconnect from the existing owner.
   * @return True after an exact OK reply.
   */
  bool disconnect() { return ok("DISCONNECT"); }
};

/** @brief Translate operation failures without exposing control commands or credentials.
 * @param error Writable diagnostic. @return False.
 */
bool failure(Text &error) {
  int saved = errno;
  const char *message = N_("Cannot communicate with the Wi-Fi authentication service.");
  if (saved == EACCES) message = N_("Wi-Fi authentication failed. Check the password and try again.");
  if (saved == ETIMEDOUT) message = N_("Wi-Fi authentication timed out.");
  if (saved == ECANCELED) message = N_("Wi-Fi authentication cancelled.");
  if (saved == EBUSY) message = N_("Another Wi-Fi connection operation is running on this interface.");
  error.set(message);
  errno = saved;
  return false;
}
}

/** @copydoc supplicant_present */
bool supplicant_present(const char *interface) {
  if (!interface_name(interface)) return false;
  char path[sizeof(sockaddr_un::sun_path)];
  snprintf(path, sizeof(path), "/run/wpa_supplicant/%s", interface);
  struct stat state{};
  return !lstat(path, &state) && S_ISSOCK(state.st_mode) && state.st_uid == 0;
}

/** @copydoc supplicant_prepare */
bool supplicant_prepare(const char *interface) {
  if (!interface_name(interface)) { errno = EINVAL; return false; }
  if (supplicant_present(interface)) return true;
  char unit[128] = "reliefos-wifi@";
  size_t used = strlen(unit);
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(interface); *p; ++p) {
    if (*p == '-') {
      memcpy(unit + used, "\\x2d", 4);
      used += 4;
    } else unit[used++] = *p;
  }
  memcpy(unit + used, ".service", sizeof(".service"));
  pid_t child = fork();
  if (!child) {
    execl("/usr/bin/systemctl", "systemctl", "start", "--quiet", "--no-block", "--", unit, static_cast<char *>(nullptr));
    _exit(127);
  }
  if (child < 0) return false;
  int status;
  pid_t got;
  do { got = waitpid(child, &status, 0); } while (got < 0 && errno == EINTR);
  if (got != child || !WIFEXITED(status) || WEXITSTATUS(status)) { errno = EIO; return false; }
  uint64_t deadline = milliseconds() + 5000;
  while (milliseconds() < deadline) {
    if (supplicant_present(interface)) return true;
    poll(nullptr, 0, 50);
  }
  errno = ETIMEDOUT;
  return false;
}

/** @copydoc supplicant_connect */
bool supplicant_connect(const Request &request, Text &error, const char *controls, const char *temporary) {
  Text validation;
  if (request.op != Op::WifiConnect || !validate(request, validation)) { errno = EINVAL; return failure(error); }
  Cancellation cancellation;
  bool connected;
  int saved;
  {
    Control control;
    connected = control.open(request.a.c_str(), controls, temporary) && control.authenticate(request);
    saved = errno;
  }
  if (!connected) { errno = saved; return failure(error); }
  return true;
}

/** @copydoc supplicant_disconnect */
bool supplicant_disconnect(const char *interface, Text &error) {
  Cancellation cancellation;
  Control control;
  if (!interface_name(interface)) { errno = EINVAL; return failure(error); }
  if (!control.open(interface, "/run/wpa_supplicant", "/run") || !control.disconnect()) return failure(error);
  return true;
}
}
