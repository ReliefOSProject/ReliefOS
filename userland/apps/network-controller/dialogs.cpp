#include "window.h"
#include <FL/fl_ask.H>
#include <unistd.h>

namespace nc {
/** @brief Let the desktop polkit agent authenticate the restricted network worker. */
bool authenticate(Session &session) {
  if (session.launch(geteuid() == 0 ? Auth::Direct : Auth::Polkit)) {
    while (session.alive() && !session.ready() && session.problem.empty()) {
      session.pump();
      Fl::wait(.025);
    }
    if (session.ready()) return true;
  }
  fl_alert("%s", T("Could not authorize network management."));
  return false;
}
} // namespace nc
