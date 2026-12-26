/* SPDX-License-Identifier: Apache-2.0 */
#include "wifi.h"
#include "../fltk_support.h"
#include <FL/Fl_Button.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Secret_Input.H>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

namespace nc {
namespace {
/** @brief Read elapsed monotonic seconds. @return Timestamp for refresh scheduling. */
double seconds() {
  timespec now{};
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec + now.tv_nsec / 1e9;
}
/** @brief Collect credentials for one immutable BSS identity in a modal dialog. */
class PasswordWindow : public Fl_Double_Window {
  Request &request_;
  Fl_Secret_Input *password_;
  Fl_Box *message_;
  Fl_Return_Button *connect_;
  bool accepted_ = false;

  /** @brief Validate submitted credentials or close without modifying the request.
   * @param widget Event source. @param context Live credential dialog.
   */
  static void action(Fl_Widget *widget, void *context) {
    auto *window = static_cast<PasswordWindow *>(context);
    if (widget == window->connect_) {
      Text password, error;
      if (!password.set(window->password_->value())) return;
      window->request_.password = password;
      if (!validate(window->request_, error)) {
        window->request_.password.clear();
        window->message_->copy_label(window->request_.security == WirelessSecurity::Wpa2Psk ?
            T("Enter 8–63 password bytes or a 64-digit hexadecimal key.") :
            T("Enter a WPA3 password of 1–255 bytes."));
        window->password_->take_focus();
        return;
      }
      window->accepted_ = true;
    }
    window->password_->value("");
    window->hide();
  }
public:
  /** @brief Build a masked credential prompt for the selected security policy.
   * @param request Candidate identity and policy, updated only on valid submission.
   * @param ssid Display-safe network label, copied by the dialog.
   */
  PasswordWindow(Request &request, const char *ssid)
      : Fl_Double_Window(540, 236, T("Wi-Fi password")), request_(request) {
    callback(action, this);
    auto *network = new Fl_Box(20, 14, 500, 44);
    network->copy_label(ssid);
    network->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    password_ = new Fl_Secret_Input(112, 72, 408, 32, T("Password"));
    message_ = new Fl_Box(20, 116, 500, 54, T("The password is stored in memory."));
    message_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    auto *cancel_button = new Fl_Button(260, 190, 124, 30, T("Cancel"));
    connect_ = new Fl_Return_Button(396, 190, 124, 30, T("Connect"));
    cancel_button->callback(action, this);
    connect_->callback(action, this);
    end();
    set_modal();
    reliefos_fltk::style(this);
  }
  /** @brief Run the modal event loop while retaining the copied connection identity.
   * @return True after valid credential submission.
   */
  bool ask() {
    Fl::disable_im();
    show();
    password_->take_focus();
    while (shown()) Fl::wait();
    Fl::enable_im();
    return accepted_;
  }
};
/** @brief A wireless window whose I/O runs exclusively through the worker. */
class WifiWindow : public Fl_Double_Window {
  Session &session_;
  Fl_Choice *devices_;
  Fl_Button *scan_, *connect_, *disconnect_, *reload_;
  Fl_Hold_Browser *networks_;
  Fl_Box *connection_, *detail_, *message_;
  Array<Interface> interfaces_;
  Array<WirelessBss> rows_;
  Text selected_, selected_bssid_, response_;
  Op operation_ = Op::Snapshot;
  Request pending_request_;
  unsigned id_ = 0;
  bool busy_ = false, closing_ = false, snapshot_pending_ = false, request_pending_ = false;
  double refreshed_ = 0;

  /** @brief Identify a read-only observation that can precede a queued user action.
   * @return True for adapter or wireless status queries.
   */
  bool observing() const { return operation_ == Op::Snapshot || operation_ == Op::WifiStatus; }

  /** @brief Refresh enabled actions from the actual selection and worker state. */
  void controls() {
    bool usable = session_.ready() && session_.alive() && !request_pending_ && (!busy_ || observing());
    devices_->deactivate();
    scan_->deactivate();
    connect_->deactivate();
    disconnect_->deactivate();
    reload_->deactivate();
    if (usable) {
      reload_->activate();
      if (!selected_.empty()) {
        devices_->activate();
        scan_->activate();
        for (size_t n = 0; n < rows_.size(); ++n)
          if (rows_[n].associated) disconnect_->activate();
        int n = networks_->value() - 1;
        if (n >= 0 && size_t(n) < rows_.size() && !rows_[n].associated &&
            rows_[n].security != WirelessSecurity::Unsupported && !(rows_[n].ssid_hex == "-"))
          connect_->activate();
      }
    }
  }
  /** @brief Show a bounded, copied worker or UI diagnostic. @param text Message. */
  void message(const char *text) { message_->copy_label(text); }
  /** @brief Combine current association with the interface's actual IPv4 state. */
  void state() {
    const char *ssid = nullptr, *address = nullptr;
    for (size_t n = 0; n < rows_.size(); ++n)
      if (rows_[n].associated) ssid = rows_[n].ssid.c_str();
    for (size_t n = 0; n < interfaces_.size(); ++n)
      if (interfaces_[n].name == selected_) address = interfaces_[n].address.c_str();
    char text[512];
    if (ssid)
      snprintf(text, sizeof(text), "%s %s    |    IPv4 %s", T("Connected to"), ssid,
               address && *address ? address : T("waiting for DHCP"));
    else
      snprintf(text, sizeof(text), "%s", selected_.empty() ? T("No Wi-Fi adapter found") : T("Disconnected"));
    connection_->copy_label(text);
  }
  /** @brief Display the exact selected BSS identity and connection support. */
  void details() {
    int n = networks_->value() - 1;
    char text[320] = {};
    if (n >= 0 && size_t(n) < rows_.size()) {
      const auto &row = rows_[n];
      selected_bssid_ = row.bssid;
      snprintf(text, sizeof(text), "%s    %u MHz    %s", row.bssid.c_str(), row.frequency,
               T(wireless_security_name(row.security)));
    }
    detail_->copy_label(text);
    controls();
  }
  /** @brief Rebuild real scan rows, preserving the selected BSSID across refreshes. */
  void populate() {
    networks_->clear();
    for (size_t n = 0; n < rows_.size(); ++n) {
      const auto &row = rows_[n];
      char text[512];
      snprintf(text, sizeof(text), "%s\t%.0f dBm\t%s\t%s", row.ssid.c_str(),
               row.signal_mbm / 100.0, T(wireless_security_name(row.security)),
               row.associated ? T("Connected") : "");
      networks_->add(text);
      if (row.bssid == selected_bssid_ || (selected_bssid_.empty() && row.associated)) networks_->value(n + 1);
    }
    details();
    state();
  }
  /** @brief Send a prepared operation after the previous worker response is complete.
   * @param request Copied adapter and BSS identity. @return True when sent.
   */
  bool submit(const Request &request) {
    if (!session_.send(request, ++id_)) {
      message(T("Cannot send the Wi-Fi operation."));
      controls();
      return false;
    }
    operation_ = request.op;
    response_.clear();
    busy_ = true;
    if (request.op == Op::WifiScan) message(T("Scanning for networks…"));
    if (request.op == Op::WifiConnect) message(T("Connecting…"));
    if (request.op == Op::WifiDisconnect) message(T("Disconnecting…"));
    controls();
    return true;
  }
  /** @brief Preserve a user action and its BSS while a read-only refresh finishes.
   * @param op Operation. @return True when sent or retained for the next worker turn.
   */
  bool start(Op op) {
    if (request_pending_ || (busy_ && !observing()) || !session_.ready()) return false;
    Request request;
    request.op = op;
    if (op != Op::Snapshot) request.a = selected_;
    if (op == Op::WifiConnect) {
      int n = networks_->value() - 1;
      if (n < 0 || size_t(n) >= rows_.size()) return false;
      const auto &row = rows_[n];
      char frequency[16];
      snprintf(frequency, sizeof(frequency), "%u", row.frequency);
      request.b = row.ssid_hex;
      request.c = row.bssid;
      if (!request.d.set(frequency)) return false;
      if (row.security == WirelessSecurity::Unsupported) return false;
      request.security = row.security == WirelessSecurity::Wpa2Wpa3 ? WirelessSecurity::Wpa3Sae : row.security;
      if (request.security != WirelessSecurity::Open) {
        PasswordWindow prompt(request, row.ssid.c_str());
        if (!prompt.ask()) return false;
      }
    }
    if (busy_) {
      pending_request_ = request;
      request_pending_ = true;
      controls();
      return true;
    }
    return submit(request);
  }
  /** @brief Commit one complete worker response and schedule dependent work.
   * @param code Real worker exit status.
   */
  void finish(int code) {
    busy_ = false;
    refreshed_ = seconds();
    if (code) {
      message(response_.empty() ? T("Wi-Fi operation failed.") : response_.c_str());
      snapshot_pending_ = false;
    } else if (operation_ == Op::Snapshot) {
      Array<Interface> next;
      Text gateway, dns;
      if (!parse_snapshot(response_, next, gateway, dns)) {
        message(T("Invalid interface response."));
      } else {
        interfaces_.swap(next);
        devices_->clear();
        Text device;
        for (size_t n = 0; n < interfaces_.size(); ++n) {
          const auto &iface = interfaces_[n];
          if (!iface.wireless) continue;
          devices_->add(iface.name.c_str());
          if (device.empty()) device = iface.name;
          if (iface.name == selected_) {
            device = selected_;
            devices_->value(devices_->size() - 2);
          }
        }
        if (devices_->value() < 0 && !device.empty()) devices_->value(0);
        bool changed = device != selected_;
        selected_ = device;
        state();
        if (changed) {
          selected_bssid_.clear();
          rows_.clear();
          populate();
          if (!selected_.empty()) start(Op::WifiScan);
        }
      }
    } else {
      Array<WirelessBss> next;
      if (!parse_wireless(response_, next)) {
        message(T("Invalid Wi-Fi response."));
      } else {
        int selected = networks_->value() - 1;
        if (selected >= 0 && size_t(selected) < rows_.size())
          selected_bssid_ = rows_[selected].bssid;
        rows_.swap(next);
        populate();
        if (operation_ == Op::WifiScan)
          message(rows_.empty() ? T("No networks found. Scan again to retry.") : T("Select a network to connect."));
        if (operation_ == Op::WifiConnect) message(T("Connected."));
        if (operation_ == Op::WifiDisconnect) message(T("Disconnected."));
        snapshot_pending_ = true;
      }
    }
    controls();
  }
  /** @brief Consume bounded worker packets, committing list updates after mouse release. */
  void pump() {
    if (Fl::pushed()) return;
    session_.pump();
    for (size_t n = 0; n < session_.events.size(); ++n) {
      const auto &packet = session_.events[n];
      if (!busy_ || packet.id != id_) continue;
      if (packet.kind == Kind::Output && !append(response_, packet.body.c_str(), packet.body.size())) {
        session_.stop();
        message(T("Wi-Fi response is too large."));
        break;
      }
      if (packet.kind == Kind::Done) {
        if (request_pending_) {
          busy_ = false;
          request_pending_ = false;
          snapshot_pending_ = false;
          Request next = pending_request_;
          pending_request_ = Request{};
          submit(next);
        } else {
          finish(atoi(packet.body.c_str()));
        }
      }
    }
    session_.events.clear();
    if (!session_.alive()) {
      busy_ = false;
      message(T("Network worker disconnected. Reopen Wi-Fi to authenticate."));
      controls();
    } else if (!busy_ && snapshot_pending_) {
      snapshot_pending_ = false;
      start(Op::Snapshot);
    } else if (!busy_ && seconds() - refreshed_ > 3) {
      start(selected_.empty() ? Op::Snapshot : Op::WifiStatus);
    }
  }
  /** @brief Process one FLTK timer tick. @param context Borrowed live window. */
  static void timer(void *context) {
    auto *window = static_cast<WifiWindow *>(context);
    window->pump();
    if (!window->closing_) Fl::repeat_timeout(.05, timer, context);
  }
  /** @brief Handle selector actions. @param widget Event source. @param context Live window. */
  static void action(Fl_Widget *widget, void *context) {
    auto *window = static_cast<WifiWindow *>(context);
    if (widget == window) {
      window->closing_ = true;
      window->session_.stop();
      window->hide();
    } else if (widget == window->networks_) {
      window->details();
    } else if (!window->busy_ || window->observing()) {
      if (widget == window->devices_) {
        const Fl_Menu_Item *item = window->devices_->mvalue();
        if (!item) return;
        window->selected_.set(item->label());
        window->selected_bssid_.clear();
        window->networks_->clear();
        window->rows_.clear();
        window->start(Op::WifiScan);
      } else if (widget == window->reload_) window->start(Op::Snapshot);
      else if (widget == window->scan_) window->start(Op::WifiScan);
      else if (widget == window->connect_) window->start(Op::WifiConnect);
      else if (widget == window->disconnect_) window->start(Op::WifiDisconnect);
    }
  }
public:
  /** @brief Construct the compact wireless selector. @param session Borrowed ready worker. */
  explicit WifiWindow(Session &session) : Fl_Double_Window(720, 450, T("Wi-Fi networks")), session_(session) {
    xclass("reliefos-wifi");
    callback(action, this);
    devices_ = new Fl_Choice(88, 14, 208, 30, T("Adapter"));
    reload_ = new Fl_Button(308, 14, 120, 30, T("Adapters"));
    scan_ = new Fl_Button(580, 14, 124, 30, T("Scan"));
    connection_ = new Fl_Box(16, 56, 688, 32, T("Reading adapters…"));
    connection_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto *network_header = new Fl_Box(24, 96, 240, 24, T("Network"));
    auto *signal_header = new Fl_Box(270, 96, 90, 24, T("Signal"));
    auto *security_header = new Fl_Box(360, 96, 200, 24, T("Security"));
    auto *status_header = new Fl_Box(560, 96, 134, 24, T("Status"));
    Fl_Box *headers[] = {network_header, signal_header, security_header, status_header};
    for (auto *header : headers) header->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    networks_ = new Fl_Hold_Browser(16, 122, 688, 180);
    static const int columns[] = {250, 90, 200, 0};
    networks_->column_widths(columns);
    networks_->format_char(0);
    networks_->textsize(15);
    networks_->linespacing(12);
    detail_ = new Fl_Box(16, 310, 688, 26);
    detail_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    message_ = new Fl_Box(16, 342, 688, 48, T("Reading Wi-Fi state…"));
    message_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    disconnect_ = new Fl_Button(436, 404, 128, 30, T("Disconnect"));
    connect_ = new Fl_Button(576, 404, 128, 30, T("Connect"));
    Fl_Widget *actions[] = {devices_, reload_, scan_, networks_, connect_, disconnect_};
    for (auto *widget : actions) widget->callback(action, this);
    end();
    resizable(networks_);
    size_range(720, 450);
    reliefos_fltk::style(this);
    start(Op::Snapshot);
    Fl::add_timeout(.05, timer, this);
  }
  /** @brief Remove callbacks before the worker and widgets are destroyed. */
  ~WifiWindow() override { Fl::remove_timeout(timer, this); }
};
}
/** @copydoc wifi_window */
int wifi_window(Session &session) {
  WifiWindow window(session);
  window.show();
  return Fl::run();
}
/** @copydoc open_wifi_selector */
pid_t open_wifi_selector() {
  pid_t child = fork();
  if (!child) {
    execl("/usr/bin/network-controller", "network-controller", "--wifi", static_cast<char *>(nullptr));
    _exit(127);
  }
  return child;
}
}
