#include "window.h"
#include "worker.h"
#include "wifi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/** @brief Start the authenticated controller, wireless selector or unprivileged tray.
 * @param argc Argument count. @param argv Process arguments.
 * @return Event-loop result, or failure for invalid arguments or authorization.
 */
int main(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "--worker"))
    return nc::worker_main();
  if (argc == 2 && !strcmp(argv[1], "--tray"))
    return nc::wifi_tray();
  if (argc == 6 && !strcmp(argv[1], "--wifi-menu")) {
    int values[4];
    for (int i = 0; i < 4; ++i) {
      char *end = nullptr;
      long value = strtol(argv[i + 2], &end, 10);
      if (end == argv[i + 2] || *end || value < -65536 || value > 65536) return 2;
      values[i] = value;
    }
    const nc::WifiAnchor anchor{values[0], values[1], values[2], values[3]};
    if (anchor.width <= 0 || anchor.height <= 0) return 2;
    reliefos_fltk::init("network-controller");
    nc::Session session;
    const bool observe = geteuid() != 0;
    if (observe && !session.launch(nc::Auth::Observe)) return 1;
    if (!observe && !nc::authenticate(session)) return 1;
    return nc::wifi_window(session, &anchor, observe);
  }
  bool wifi = argc == 2 && !strcmp(argv[1], "--wifi");
  if (argc != 1 && !wifi) {
    fputs("Usage: network-controller [--wifi|--tray]\n", stderr);
    return 2;
  }
  reliefos_fltk::init("network-controller");
  nc::Session session;
  if (!nc::authenticate(session))
    return 1;
  if (wifi) return nc::wifi_window(session);
  nc::App app(session);
  app.show();
  return Fl::run();
}
