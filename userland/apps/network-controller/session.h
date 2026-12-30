#ifndef NETWORK_CONTROLLER_SESSION_H
#define NETWORK_CONTROLLER_SESSION_H
#include "model.h"
#include <sys/types.h>
namespace nc {
enum class Auth { Direct, Polkit, Observe };
class Session {
  pid_t pid_ = -1;
  int input_ = -1, output_ = -1, errors_ = -1;
  Text incoming_, outgoing_, diagnostics_;
  size_t sent_ = 0;
  bool ready_ = false, closing_ = false;
  double started_ = 0;
  void error(const char *);
  void drain(int &, bool);

public:
  Array<Packet> events;
  Text problem;
  ~Session();
  bool launch(Auth);
  void pump();
  bool send(const Request &, unsigned id);
  void stop();
  bool ready() const { return ready_; }
  bool alive() const { return pid_ > 0; }
};
} // namespace nc
#endif
