#include "window.h"
#include "worker.h"
#include "wifi.h"
#include <stdio.h>
#include <string.h>
/** @brief Start the authenticated controller, wireless selector or unprivileged tray.
 * @param argc Argument count. @param argv Process arguments.
 * @return Event-loop result, or failure for invalid arguments or authorization.
 */
int main(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "--worker"))
    return nc::worker_main();
  if (argc == 2 && !strcmp(argv[1], "--tray"))
    return nc::wifi_tray();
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
