/* SPDX-License-Identifier: Apache-2.0 */
#include "supplicant.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace nc;

/** @brief One deterministic control-protocol outcome. */
enum class Outcome { Connected, WrongKey, Cancelled, ConfigurationRejected, WrongIdentity, Truncated, Concurrent, SaveFailed };

/** @brief Require an exact command without printing its credential-bearing contents.
 * @param actual Received datagram. @param expected Expected datagram.
 */
static void expect(const char *actual, const char *expected) { assert(!strcmp(actual, expected)); }

/** @brief Serve an isolated protocol peer and verify every state-changing command.
 * @param fd Bound fake daemon socket. @param client Worker process identity.
 * @param outcome Requested result. @param sae Verify SAE credential encoding.
 * @param directory Private control and lock directory.
 */
static void daemon_loop(int fd, pid_t client, Outcome outcome, bool sae, const char *directory,
                        bool save) {
  bool selected = false, rolled_back = false, previous_restored = false;
  bool enabled_restored = false, old_removed = false, key_set = false;
  sockaddr_un monitor{};
  socklen_t monitor_size = 0;
  unsigned statuses = 0;
  for (;;) {
    pollfd ready{fd, POLLIN, 0};
    int available = poll(&ready, 1, 4000);
    assert(available > 0);
    char command[2048]{};
    sockaddr_un peer{};
    socklen_t peer_size = sizeof(peer);
    ssize_t count = recvfrom(fd, command, sizeof(command) - 1, 0,
                             reinterpret_cast<sockaddr *>(&peer), &peer_size);
    assert(count > 0);
    const char *response = "OK\n";
    bool stop = false, notify = false, interrupt = false;
    if (!strcmp(command, "PING")) response = "PONG\n";
    else if (!strcmp(command, "LIST_NETWORKS"))
      response = "network id / ssid / bssid / flags\n7\tprevious\tany\t[CURRENT]\n8\told-selector\tany\t[DISABLED]\n";
    else if (!strcmp(command, "GET_NETWORK 7 id_str")) response = save ? "\"reliefos-wifi:6f74686572\"" : "FAIL\n";
    else if (!strcmp(command, "GET_NETWORK 8 id_str")) response = save ? "\"reliefos-wifi:410042\"" : "\"reliefos-wifi\"";
    else if (!strcmp(command, "ADD_NETWORK")) response = "9\n";
    else if (!strncmp(command, "SET_NETWORK 9 ", 14)) {
      const char *field = command + 14;
      if (!strncmp(field, "ssid ", 5)) expect(field, "ssid 410042");
      else if (!strncmp(field, "bssid ", 6))
        expect(field, save && selected ? "bssid any" : "bssid 02:51:41:00:00:01");
      else if (!strncmp(field, "scan_freq ", 10))
        expect(field, save && selected ? "scan_freq 0" : "scan_freq 2412");
      else if (!strncmp(field, "id_str ", 7))
        expect(field, save ? "id_str \"reliefos-wifi:410042\"" : "id_str \"reliefos-wifi\"");
      else if (!strncmp(field, "proto ", 6)) expect(field, "proto RSN");
      else if (!strncmp(field, "pairwise ", 9)) expect(field, "pairwise CCMP");
      else if (!strncmp(field, "group ", 6)) {
        expect(field, "group CCMP");
        if (outcome == Outcome::ConfigurationRejected) response = "FAIL\n";
      } else if (!strncmp(field, "key_mgmt ", 9)) expect(field, sae ? "key_mgmt SAE" : "key_mgmt WPA-PSK");
      else if (!strncmp(field, "ieee80211w ", 11)) expect(field, sae ? "ieee80211w 2" : "ieee80211w 1");
      else if (!strncmp(field, "psk ", 4)) {
        expect(field, "psk \"0123456789abcdef0123456789abcdef\"");
        key_set = true;
      } else if (!strncmp(field, "sae_password ", 13)) {
        expect(field, "sae_password 703b225c0a");
        key_set = true;
      } else assert(false);
    } else if (!strcmp(command, "ATTACH")) {
      monitor = peer;
      monitor_size = peer_size;
    } else if (!strcmp(command, "SELECT_NETWORK 9")) {
      assert(key_set && monitor_size);
      selected = true;
      if (outcome == Outcome::Concurrent) {
        Request competing;
        competing.op = Op::WifiConnect;
        competing.security = WirelessSecurity::Wpa2Psk;
        assert(competing.a.set("wlan0") && competing.b.set("410042") &&
               competing.c.set("02:51:41:00:00:01") && competing.d.set("2412") &&
               competing.password.set("0123456789abcdef0123456789abcdef"));
        Text error;
        assert(!supplicant_connect(competing, error, directory, directory));
        assert(errno == EBUSY);
      }
    } else if (!strcmp(command, "STATUS")) {
      assert(selected);
      ++statuses;
      response = "wpa_state=COMPLETED\nid=9\nbssid=02:51:41:00:00:01\n";
      if (outcome == Outcome::WrongKey || outcome == Outcome::Cancelled)
        response = "wpa_state=4WAY_HANDSHAKE\nid=9\nbssid=02:51:41:00:00:01\n";
      if (outcome == Outcome::WrongIdentity && statuses == 1)
        response = "wpa_state=COMPLETED\nid=7\nbssid=02:51:41:00:00:02\n";
      notify = outcome == Outcome::WrongKey || (outcome == Outcome::WrongIdentity && statuses == 1);
      interrupt = outcome == Outcome::Cancelled;
      if (outcome == Outcome::Truncated) {
        char oversized[17000];
        memset(oversized, 'x', sizeof(oversized));
        assert(sendto(fd, oversized, sizeof(oversized), 0,
                      reinterpret_cast<sockaddr *>(&peer), peer_size) == ssize_t(sizeof(oversized)));
        continue;
      }
    } else if (!strcmp(command, "REMOVE_NETWORK 9")) {
      assert(outcome != Outcome::Connected && outcome != Outcome::WrongIdentity);
      rolled_back = true;
      stop = !selected;
    } else if (!strcmp(command, "SELECT_NETWORK 7")) {
      assert(rolled_back);
      previous_restored = true;
    } else if (!strcmp(command, "ENABLE_NETWORK 7 no-connect")) {
      enabled_restored = true;
      stop = rolled_back;
      if (rolled_back) assert(previous_restored);
    } else if (!strcmp(command, "REMOVE_NETWORK 8")) {
      assert(selected && enabled_restored && !rolled_back);
      old_removed = true;
      stop = true;
    } else assert(false);
    assert(sendto(fd, response, strlen(response), 0,
                  reinterpret_cast<sockaddr *>(&peer), peer_size) == ssize_t(strlen(response)));
    if (notify) {
      const char *event = outcome == Outcome::WrongKey ?
          "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=9 reason=WRONG_KEY" :
          "<3>CTRL-EVENT-CONNECTED";
      assert(sendto(fd, event, strlen(event), 0, reinterpret_cast<sockaddr *>(&monitor), monitor_size) == ssize_t(strlen(event)));
    }
    if (interrupt) assert(!kill(client, SIGTERM));
    if (stop) {
      assert(old_removed || rolled_back);
      _exit(0);
    }
  }
}

/** @brief Verify authentication, identity matching and rollback against an isolated daemon.
 * @param directory Owned test directory. @param outcome Fixture outcome. @param sae SAE policy.
 */
static void scenario(const char *directory, Outcome outcome, bool sae = false,
                     const char *profiles = nullptr) {
  char socket_path[sizeof(sockaddr_un::sun_path)];
  snprintf(socket_path, sizeof(socket_path), "%s/wlan0", directory);
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  assert(strlen(socket_path) < sizeof(address.sun_path));
  strcpy(address.sun_path, socket_path);
  int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  assert(fd >= 0 && !bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)));
  pid_t parent = getpid(), daemon = fork();
  assert(daemon >= 0);
  if (!daemon) daemon_loop(fd, parent, outcome, sae, directory, profiles);
  close(fd);
  Request request;
  request.op = Op::WifiConnect;
  assert(request.a.set("wlan0") && request.b.set("410042") &&
         request.c.set("02:51:41:00:00:01") && request.d.set("2412"));
  request.security = sae ? WirelessSecurity::Wpa3Sae : WirelessSecurity::Wpa2Psk;
  assert(request.password.set(sae ? "p;\"\\\n" : "0123456789abcdef0123456789abcdef"));
  Text error;
  bool result = supplicant_connect(request, error, directory, directory, profiles);
  int saved = errno;
  assert(result == (outcome == Outcome::Connected || outcome == Outcome::WrongIdentity ||
                    outcome == Outcome::Concurrent));
  assert(!strstr(error.c_str(), request.password.c_str()));
  if (outcome == Outcome::Cancelled) assert(saved == ECANCELED);
  if (outcome == Outcome::WrongKey) assert(saved == EACCES);
  if (outcome == Outcome::Truncated) assert(saved == EPROTO);
  if (outcome == Outcome::SaveFailed)
    assert(error == "Cannot save this Wi-Fi network for automatic connection.");
  int status;
  assert(waitpid(daemon, &status, 0) == daemon && WIFEXITED(status) && !WEXITSTATUS(status));
  assert(!unlink(socket_path));
}

static void check_profile(const char *path, const char *expected) {
  struct stat st{};
  assert(!lstat(path, &st));
  assert(S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600 && st.st_uid == geteuid());
  FILE *f = fopen(path, "r");
  assert(f);
  char buffer[1024]{};
  assert(fread(buffer, 1, sizeof(buffer) - 1, f) == strlen(expected));
  assert(!ferror(f) && !fclose(f));
  expect(buffer, expected);
}

/** @brief Check replacement, private permissions and preservation after failures. */
static void saved_profiles(const char *directory) {
  char profiles[512], path[544];
  snprintf(profiles, sizeof(profiles), "%s/profiles", directory);
  snprintf(path, sizeof(path), "%s/wlan0+410042.conf", profiles);
  assert(!mkdir(profiles, 0700));
  scenario(directory, Outcome::WrongKey, false, profiles);
  assert(access(path, F_OK) == -1 && errno == ENOENT);
  scenario(directory, Outcome::Connected, false, profiles);
  const char *wpa2 = "network={\n\tssid=410042\n\tid_str=\"reliefos-wifi:410042\"\n"
      "\tproto=RSN\n\tpairwise=CCMP\n\tgroup=CCMP\n\tkey_mgmt=WPA-PSK\n\tieee80211w=1\n"
      "\tpsk=\"0123456789abcdef0123456789abcdef\"\n}\n";
  check_profile(path, wpa2);
  scenario(directory, Outcome::WrongKey, false, profiles);
  check_profile(path, wpa2);
  assert(!chmod(profiles, 0755));
  scenario(directory, Outcome::SaveFailed, true, profiles);
  check_profile(path, wpa2);
  assert(!chmod(profiles, 0700));
  scenario(directory, Outcome::Connected, true, profiles);
  check_profile(path, "network={\n\tssid=410042\n\tid_str=\"reliefos-wifi:410042\"\n"
      "\tproto=RSN\n\tpairwise=CCMP\n\tgroup=CCMP\n\tkey_mgmt=SAE\n\tieee80211w=2\n"
      "\tsae_password=703b225c0a\n}\n");
  assert(!unlink(path) && !rmdir(profiles));
}

/** @brief Reject lock aliases and unsafe types before contacting the daemon.
 * @param directory Private test directory containing the released regular lock.
 */
static void lock_validation(const char *directory) {
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  snprintf(address.sun_path, sizeof(address.sun_path), "%s/wlan0", directory);
  int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  assert(fd >= 0 && !bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)));
  char path[512], backup[512];
  snprintf(path, sizeof(path), "%s/.nc-wifi-wlan0.lock", directory);
  snprintf(backup, sizeof(backup), "%s/lock-backup", directory);
  Request request;
  request.op = Op::WifiConnect;
  request.security = WirelessSecurity::Wpa2Psk;
  assert(request.a.set("wlan0") && request.b.set("410042") &&
         request.c.set("02:51:41:00:00:01") && request.d.set("2412") &&
         request.password.set("0123456789abcdef0123456789abcdef"));
  Text error;
  assert(!chmod(path, 0644));
  assert(!supplicant_connect(request, error, directory, directory) && errno == EACCES);
  assert(!chmod(path, 0600) && !link(path, backup));
  assert(!supplicant_connect(request, error, directory, directory) && errno == EACCES);
  assert(!unlink(backup) && !rename(path, backup) && !symlink(backup, path));
  assert(!supplicant_connect(request, error, directory, directory) && errno == ELOOP);
  assert(!unlink(path) && !mkfifo(path, 0600));
  assert(!supplicant_connect(request, error, directory, directory) && errno == EACCES);
  assert(!unlink(path) && !rename(backup, path));
  pollfd ready{fd, POLLIN, 0};
  assert(!poll(&ready, 1, 0));
  close(fd);
  assert(!unlink(address.sun_path));
}

/** @brief Run reversible authentication scenarios in an owned temporary directory.
 * @param argc Argument count. @param argv Test directory argument. @return Zero on success.
 */
int main(int argc, char **argv) {
  assert(argc == 2);
  scenario(argv[1], Outcome::Connected);
  scenario(argv[1], Outcome::Connected, true);
  scenario(argv[1], Outcome::WrongIdentity);
  scenario(argv[1], Outcome::WrongKey);
  scenario(argv[1], Outcome::Cancelled);
  scenario(argv[1], Outcome::ConfigurationRejected);
  scenario(argv[1], Outcome::Truncated);
  scenario(argv[1], Outcome::Concurrent);
  lock_validation(argv[1]);
  saved_profiles(argv[1]);
  puts("PASS Wi-Fi authentication control, explicit WPA2/WPA3 policy, credentials, identity and rollback");
  puts("PASS Wi-Fi concurrent selection and lock-file isolation");
  puts("PASS Wi-Fi persistent profiles, replacement, file permissions and failure rollback");
}
