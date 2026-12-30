/* SPDX-License-Identifier: Apache-2.0 */
#include "wifi.h"
#include "wifi_icon.h"
#include "wifi_status.h"
#include "wireless.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace nc {
namespace {
volatile sig_atomic_t stopping = 0;
/** @brief Request orderly tray shutdown. @param signal_number Delivered signal. */
void stop(int signal_number) { (void)signal_number; stopping = 1; }
/** @brief Preserve X11 error diagnostics during manager restart races.
 * @param display Connection. @param event Error. @return Zero after recording it.
 */
int xerror(Display *display, XErrorEvent *event) {
  char text[256];
  XGetErrorText(display, event->error_code, text, sizeof(text));
  fprintf(stderr, "[wifi-tray] X11 error %s (request %u)\n", text, event->request_code);
  return 0;
}
/** @brief A standard XEmbed icon that opens the FLTK selector on demand. */
class Tray {
  struct LinkSample {
    WifiLinkState link;
    int dbm;
  };

  Display *display_;
  Window root_, window_ = None;
  Atom selection_, manager_, opcode_;
  pid_t child_ = -1;
  LinkSample drawn_{WifiLinkState::Unknown, unknown_signal_dbm};
  std::atomic<LinkSample> status_{drawn_};
  std::mutex monitor_lock_;
  std::condition_variable monitor_wakeup_;
  bool monitor_stopped_ = false;
  std::thread monitor_;

  /** @brief Sample carrier and RSSI off the X11 event loop. */
  void monitor() {
    std::unique_lock<std::mutex> lock(monitor_lock_);
    while (!monitor_stopped_) {
      lock.unlock();
      std::string device;
      LinkSample sample{WifiLinkState::Wired, unknown_signal_dbm};
      if (!wired_default_route()) sample.link = wifi_link_state("/sys/class/net", &device);
      if (!device.empty()) sample.dbm = wireless_signal(device.c_str());
      status_.store(sample);
      lock.lock();
      monitor_wakeup_.wait_for(lock, std::chrono::seconds(2), [this] {
        return monitor_stopped_;
      });
    }
  }

  /** @brief Request docking from the current IceWM tray manager. */
  void dock() {
    Window manager = XGetSelectionOwner(display_, selection_);
    if (!manager) return;
    XEvent event{};
    event.xclient.type = ClientMessage;
    event.xclient.window = manager;
    event.xclient.message_type = opcode_;
    event.xclient.format = 32;
    event.xclient.data.l[1] = 0;
    event.xclient.data.l[2] = window_;
    XSendEvent(display_, manager, False, NoEventMask, &event);
    XFlush(display_);
  }
  /** @brief Create an unmanaged icon and dock it with the current tray manager. */
  void create() {
    window_ = XCreateSimpleWindow(display_, root_, 0, 0, 24, 24, 0, 0, 0xe8edf2);
    XSetWindowAttributes attributes{};
    attributes.override_redirect = True;
    XChangeWindowAttributes(display_, window_, CWOverrideRedirect, &attributes);
    XSelectInput(display_, window_, ExposureMask | ButtonPressMask | ButtonReleaseMask | StructureNotifyMask);
    XStoreName(display_, window_, "Wi-Fi networks");
    unsigned long embed[2] = {0, 1};
    Atom info = XInternAtom(display_, "_XEMBED_INFO", False);
    XChangeProperty(display_, window_, info, info, 32, PropModeReplace,
                    reinterpret_cast<unsigned char *>(embed), 2);
    dock();
  }
  /** @brief Draw current wireless link state inside the actual tray allocation. */
  void draw() {
    drawn_ = status_.load();
    draw_wifi_icon(display_, window_, drawn_.link, drawn_.dbm);
  }
public:
  /** @brief Select the screen's standard tray manager. @param display Borrowed X11 connection. */
  explicit Tray(Display *display) : display_(display), root_(DefaultRootWindow(display)) {
    char name[64];
    snprintf(name, sizeof(name), "_NET_SYSTEM_TRAY_S%d", DefaultScreen(display));
    selection_ = XInternAtom(display, name, False);
    manager_ = XInternAtom(display, "MANAGER", False);
    opcode_ = XInternAtom(display, "_NET_SYSTEM_TRAY_OPCODE", False);
  }
  ~Tray() {
    {
      std::lock_guard<std::mutex> lock(monitor_lock_);
      monitor_stopped_ = true;
    }
    monitor_wakeup_.notify_one();
    if (monitor_.joinable()) monitor_.join();
  }
  /** @brief Claim one tray instance per screen and create its icon.
   * @return False when another instance already owns the screen.
   */
  bool initialize() {
    char name[64];
    snprintf(name, sizeof(name), "_RELIEFOS_WIFI_TRAY_S%d", DefaultScreen(display_));
    Atom singleton = XInternAtom(display_, name, False);
    XGrabServer(display_);
    bool available = !XGetSelectionOwner(display_, singleton);
    if (available) {
      Window owner = XCreateSimpleWindow(display_, root_, 0, 0, 1, 1, 0, 0, 0);
      XSetSelectionOwner(display_, singleton, owner, CurrentTime);
      create();
      XSelectInput(display_, root_, StructureNotifyMask);
    }
    XUngrabServer(display_);
    XFlush(display_);
    if (available) monitor_ = std::thread(&Tray::monitor, this);
    return available;
  }
  /** @brief Drain X11 events and reap only the selector launched by this tray. */
  void events() {
    const LinkSample current = status_.load();
    if (current.link != drawn_.link || current.dbm != drawn_.dbm) draw();
    if (child_ > 0 && waitpid(child_, nullptr, WNOHANG) == child_) child_ = -1;
    while (XPending(display_)) {
      XEvent event{};
      XNextEvent(display_, &event);
      if (event.type == ClientMessage && event.xclient.message_type == manager_ &&
          Atom(event.xclient.data.l[1]) == selection_) dock();
      else if ((event.type == Expose && event.xexpose.window == window_) ||
               (event.type == ConfigureNotify && event.xconfigure.window == window_)) draw();
      else if (event.type == ButtonRelease && event.xbutton.window == window_ &&
               event.xbutton.button == Button1 && child_ < 0) {
        XWindowAttributes size{};
        if (!XGetWindowAttributes(display_, window_, &size)) continue;
        if (event.xbutton.x < 0 || event.xbutton.y < 0 ||
            event.xbutton.x >= size.width || event.xbutton.y >= size.height) continue;
        const WifiAnchor anchor{event.xbutton.x_root - event.xbutton.x,
                                event.xbutton.y_root - event.xbutton.y,
                                size.width, size.height};
        child_ = open_wifi_selector(&anchor);
        if (child_ < 0) perror("[wifi-tray] launch selector");
      } else if (event.type == DestroyNotify && event.xdestroywindow.window == window_) {
        create();
      }
    }
  }
};
}
/** @copydoc wifi_tray */
int wifi_tray() {
  Display *display = XOpenDisplay(nullptr);
  if (!display) { fputs("[wifi-tray] Cannot open X11 display.\n", stderr); return 1; }
  XSetErrorHandler(xerror);
  fcntl(ConnectionNumber(display), F_SETFD, FD_CLOEXEC);
  struct sigaction action{};
  action.sa_handler = stop;
  sigaction(SIGTERM, &action, nullptr);
  sigaction(SIGINT, &action, nullptr);
  Tray tray(display);
  if (tray.initialize()) {
    while (!stopping) {
      tray.events();
      pollfd fd{ConnectionNumber(display), POLLIN, 0};
      if (poll(&fd, 1, 500) < 0 && errno != EINTR) break;
      if (fd.revents & (POLLHUP | POLLERR | POLLNVAL)) break;
    }
  }
  XCloseDisplay(display);
  return 0;
}
}
