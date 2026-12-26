/* SPDX-License-Identifier: Apache-2.0 */
#include "wifi.h"
#include "wifi_icon.h"
#include "wifi_status.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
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
  Display *display_;
  Window root_, window_ = None;
  Atom selection_, manager_, opcode_;
  pid_t child_ = -1;
  WifiLinkState state_ = WifiLinkState::Unknown;
  timespec next_state_check_{};

  /** @brief Refresh the icon from standard Linux wireless carrier state. */
  void refresh_state() {
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return;
    if (now.tv_sec < next_state_check_.tv_sec ||
        (now.tv_sec == next_state_check_.tv_sec && now.tv_nsec < next_state_check_.tv_nsec)) return;
    next_state_check_ = now;
    next_state_check_.tv_sec += 1;
    WifiLinkState current = wifi_link_state();
    if (current != state_) {
      state_ = current;
      draw();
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
    XSelectInput(display_, window_, ExposureMask | ButtonPressMask | StructureNotifyMask);
    XStoreName(display_, window_, "Wi-Fi networks");
    unsigned long embed[2] = {0, 1};
    Atom info = XInternAtom(display_, "_XEMBED_INFO", False);
    XChangeProperty(display_, window_, info, info, 32, PropModeReplace,
                    reinterpret_cast<unsigned char *>(embed), 2);
    dock();
  }
  /** @brief Draw current wireless link state inside the actual tray allocation. */
  void draw() {
    draw_wifi_icon(display_, window_, state_);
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
    return available;
  }
  /** @brief Drain X11 events and reap only the selector launched by this tray. */
  void events() {
    refresh_state();
    if (child_ > 0 && waitpid(child_, nullptr, WNOHANG) == child_) child_ = -1;
    while (XPending(display_)) {
      XEvent event{};
      XNextEvent(display_, &event);
      if (event.type == ClientMessage && event.xclient.message_type == manager_ &&
          Atom(event.xclient.data.l[1]) == selection_) dock();
      else if ((event.type == Expose && event.xexpose.window == window_) ||
               (event.type == ConfigureNotify && event.xconfigure.window == window_)) draw();
      else if (event.type == ButtonPress && event.xbutton.window == window_ && child_ < 0) {
        child_ = open_wifi_selector();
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
