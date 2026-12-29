/* SPDX-License-Identifier: Apache-2.0 */
#include "model.h"
#include "session.h"
#include "wifi.h"
#include "../fltk_support.h"
#include <FL/Fl_Input.H>
#include <FL/Fl_Secret_Input.H>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>

namespace nc {
namespace {
/** @brief Write a complete framed response to the real Session transport.
 * @param kind Protocol message kind. @param id Request identity.
 * @param body Credential-free response. @return True after a complete write.
 */
bool reply(Kind kind, unsigned id, const Text &body) {
  Packet packet;
  packet.kind = kind;
  packet.id = id;
  packet.body = body;
  Text frame;
  if (!encode_packet(packet, frame)) return false;
  size_t offset = 0;
  while (offset < frame.size()) {
    ssize_t count = write(STDOUT_FILENO, frame.c_str() + offset, frame.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return false;
    offset += size_t(count);
  }
  return true;
}

/** @brief Construct protocol text without retaining a borrowed buffer.
 * @param value Constant protocol text. @return Owned protocol text.
 */
Text text(const char *value) {
  Text result;
  assert(result.set(value));
  return result;
}

/** @brief Encode deterministic personal, enterprise and hidden scan rows.
 * @param connected Associated fixture row, or zero.
 * @param reordered Reverse the first two rows during the modal event loop.
 * @return A complete worker scan response.
 */
Text rows(unsigned connected, bool reordered) {
  const unsigned order[] = {reordered ? 2U : 1U, reordered ? 1U : 2U, 3, 4, 5};
  const char *names[] = {"", "52656c69656657504132", "52656c69656657504133",
                        "52656c6965665472616e736974696f6e", "52656c696566456e7465727072697365", "-"};
  const unsigned policies[] = {0, 1, 2, 3, 4, 1};
  Text result;
  for (unsigned row : order) {
    char buffer[256];
    int count = snprintf(buffer, sizeof(buffer),
        "B\t02:51:41:00:00:%02x\t2412\t-4200\t17\t%u\t%s\t%u\n",
        row, connected == row, names[row], policies[row]);
    assert(count > 0 && size_t(count) < sizeof(buffer));
    assert(append(result, buffer, size_t(count)));
  }
  return result;
}

/** @brief Publish fixture progress without serializing credentials.
 * @param attempts Number of submitted connections. @param status_reads Refresh count.
 * @param connected Associated fixture row. @param security Latest submitted policy.
 * @param reordered Whether the modal refresh changed the displayed row order.
 */
void progress(unsigned attempts, unsigned status_reads, unsigned connected, unsigned security,
              bool reordered) {
  FILE *file = fopen("/run/wifi-fixture.events", "w");
  assert(file);
  fprintf(file, "[wifi-fixture] attempts=%u refreshes=%u connected=%u security=%u reordered=%u\n",
          attempts, status_reads, connected, security, unsigned(reordered));
  assert(fclose(file) == 0);
}
} // namespace

/** @brief Serve the UI-only worker fixture through production packet framing.
 * @return Zero for an orderly shutdown, or a failed protocol invariant.
 */
int worker_main(bool) {
  unsigned attempts = 0, status_reads = 0, connected = 0, security = 0;
  bool reordered = false;
  assert(reply(Kind::Ready, 0, Text{}));
  progress(attempts, status_reads, connected, security, reordered);
  Text input;
  for (;;) {
    char buffer[4096];
    ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return count == 0 ? 0 : 1;
    assert(append(input, buffer, size_t(count)));
    Packet packet;
    int parsed;
    while ((parsed = take_packet(input, packet)) == 1) {
      Request request;
      Text error;
      assert(packet.kind == Kind::Request && decode_request(packet.body, request));
      assert(validate(request, error));
      if (request.op == Op::Quit) return 0;
      Text output;
      int result = 0;
      switch (request.op) {
      case Op::Snapshot:
        output = text(connected ?
            "I\twlan0\t192.0.2.10\t255.255.255.0\t02:51:52:01:00:01\t65\t1500\t0\t0\t0\t0\t0\t0\t1\t1\n" :
            "I\twlan0\t-\t-\t02:51:52:01:00:01\t1\t1500\t0\t0\t0\t0\t0\t0\t1\t1\n");
        break;
      case Op::WifiStatus:
        ++status_reads;
        if (FILE *state = fopen("/run/wifi-ui-state", "r")) {
          char observation[256]{};
          if (fgets(observation, sizeof(observation), state) && strstr(observation, "prompt=3"))
            reordered = true;
          fclose(state);
        }
        output = rows(connected, reordered);
        break;
      case Op::WifiScan:
        output = rows(connected, reordered);
        break;
      case Op::WifiConnect:
        ++attempts;
        security = unsigned(request.security);
        assert(request.a == "wlan0" && request.d == "2412");
        if (attempts <= 2) {
          assert(request.b == "52656c69656657504132");
          assert(request.c == "02:51:41:00:00:01");
          assert(request.security == WirelessSecurity::Wpa2Psk);
          assert(request.password == (attempts == 1 ? "reject-pass" : "accept-pass"));
        } else {
          assert(attempts <= 4 && request.security == WirelessSecurity::Wpa3Sae);
          assert(request.password == "x");
          assert(request.c == (attempts == 3 ? "02:51:41:00:00:02" : "02:51:41:00:00:03"));
          assert(request.b == (attempts == 3 ? "52656c69656657504133" : "52656c6965665472616e736974696f6e"));
        }
        if (attempts == 1) {
          result = 1;
          output = text("Authentication rejected by GUI fixture.");
        } else {
          connected = attempts - 1;
          output = rows(connected, reordered);
        }
        break;
      case Op::WifiDisconnect:
        connected = 0;
        output = rows(connected, reordered);
        break;
      default:
        assert(false);
      }
      progress(attempts, status_reads, connected, security, reordered);
      assert(reply(Kind::Output, packet.id, output));
      assert(reply(Kind::Done, packet.id, text(result ? "1" : "0")));
    }
    assert(parsed == 0);
  }
}
} // namespace nc

namespace {
/** @brief Locate a production widget by its translated label.
 * @param group Borrowed widget group. @param label Exact C-locale label.
 * @return Matching child, or null.
 */
Fl_Widget *find(Fl_Group *group, const char *label) {
  for (int index = 0; index < group->children(); ++index) {
    Fl_Widget *child = group->child(index);
    if (child->label() && !strcmp(child->label(), label)) return child;
    if (child->as_group()) {
      if (auto *match = find(child->as_group(), label)) return match;
    }
  }
  return nullptr;
}

/** @brief Observe real widgets while leaving keyboard and pointer input to QMP.
 * @param unused Unused timer context.
 */
void observe(void *unused) {
  (void)unused;
  Fl_Window *selector = nullptr, *password = nullptr;
  for (Fl_Window *window = Fl::first_window(); window; window = Fl::next_window(window)) {
    if (!window->shown() || !window->label()) continue;
    if (!strcmp(window->label(), "Wi-Fi networks")) selector = window;
    if (!strcmp(window->label(), "Wi-Fi password")) password = window;
  }
  auto *input = password ? static_cast<Fl_Input *>(find(password, "Password")) : nullptr;
  auto *connect = selector ? find(selector, "Connect") : nullptr;
  bool validation = password &&
      (find(password, "Enter 8–63 password bytes or a 64-digit hexadecimal key.") ||
       find(password, "Enter a WPA3 password of 1–255 bytes."));
  bool rejected = selector && find(selector, "Authentication rejected by GUI fixture.");
  static bool had_password = false;
  static unsigned prompts = 0;
  if (password && !had_password) ++prompts;
  had_password = password != nullptr;
  FILE *file = fopen("/run/wifi-ui-state.new", "w");
  assert(file);
  fprintf(file, "[wifi-ui] modal=%u secret=%u length=%zu validation=%u rejected=%u connect=%u prompt=%u\n",
          password != nullptr, input && input->type() == FL_SECRET_INPUT,
          input ? strlen(input->value()) : 0, validation, rejected,
          connect && connect->active(), prompts);
  assert(fclose(file) == 0);
  assert(rename("/run/wifi-ui-state.new", "/run/wifi-ui-state") == 0);
  Fl::repeat_timeout(.1, observe);
}
} // namespace

/** @brief Display the production Wi-Fi selector with an isolated protocol fixture.
 * @return The real FLTK event-loop result.
 */
int main() {
  reliefos_fltk::init("network-controller");
  nc::Session session;
  assert(session.launch(nc::Auth::Direct));
  for (unsigned attempt = 0; attempt < 200 && !session.ready(); ++attempt) {
    session.pump();
    usleep(10000);
  }
  assert(session.ready());
  Fl::add_timeout(.1, observe);
  return nc::wifi_window(session);
}
