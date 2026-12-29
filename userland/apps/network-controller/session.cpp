#include "session.h"
#include "worker.h"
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
double now() {
  struct timespec t{};
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}
void closefd(int &fd) {
  if (fd >= 0)
    close(fd);
  fd = -1;
}
bool nonblock(int fd) {
  int f = fcntl(fd, F_GETFL);
  return f >= 0 && fcntl(fd, F_SETFL, f | O_NONBLOCK) >= 0;
}
} // namespace
void Session::error(const char *message) {
  problem.set(message);
  stop();
}
Session::~Session() {
  stop();
  // Closing the request channel tells the privileged helper to cancel/reap its
  // command. Do not send signals to unrelated or privileged process groups.
  double until = now() + 3;
  while (pid_ > 0 && now() < until) {
    pump();
    struct pollfd f{-1, 0, 0};
    poll(&f, 0, 20);
  }
  if (pid_ > 0) {
    if (!ready_)
      kill(pid_, SIGTERM);
    waitpid(pid_, nullptr, WNOHANG);
  }
}
bool Session::launch(Auth auth) {
  if (alive())
    return false;
  signal(SIGPIPE, SIG_IGN);
  problem.clear();
  diagnostics_.clear();
  incoming_.clear();
  outgoing_.clear();
  events.clear();
  ready_ = closing_ = false;
  sent_ = 0;
  int in[2] = {-1, -1}, out[2] = {-1, -1}, err[2] = {-1, -1};
  auto cleanup = [&] {
    int *fds[] = {&in[0], &in[1], &out[0], &out[1], &err[0], &err[1]};
    for (int *fd : fds)
      closefd(*fd);
  };
  if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC) || pipe2(err, O_CLOEXEC)) {
    cleanup();
    problem.set("Cannot create worker channels.");
    return false;
  }
  pid_ = fork();
  if (pid_ == 0) {
    if (dup2(in[0], 0) < 0 || dup2(out[1], 1) < 0 || dup2(err[1], 2) < 0)
      _exit(125);
    cleanup();
    if (auth != Auth::Polkit)
      _exit(worker_main(auth == Auth::Observe));
    execl("/usr/bin/pkexec", "pkexec", "--disable-internal-agent", WorkerPath, (char *)nullptr);
    dprintf(2, "Cannot start system authentication: %s\n", strerror(errno));
    _exit(127);
  }
  if (pid_ < 0) {
    cleanup();
    problem.set("Cannot start network worker.");
    return false;
  }
  closefd(in[0]);
  closefd(out[1]);
  closefd(err[1]);
  input_ = in[1];
  output_ = out[0];
  errors_ = err[0];
  if (!nonblock(input_) || !nonblock(output_) || !nonblock(errors_)) {
    error("Cannot configure worker channels.");
    return false;
  }
  started_ = now();
  return true;
}
bool Session::send(const Request &r, unsigned id) {
  if (!ready_ || closing_ || outgoing_.size() > 2 * MaxPayload)
    return false;
  Text error, body, frame;
  if (!validate(r, error) || !encode_request(r, body))
    return false;
  Packet p;
  p.id = id;
  p.kind = Kind::Request;
  p.body = body;
  return encode_packet(p, frame) &&
         append(outgoing_, frame.c_str(), frame.size());
}
void Session::drain(int &fd, bool data) {
  for (size_t budget = 0; fd >= 0 && budget < 65536;) {
    char b[4096];
    ssize_t n = read(fd, b, sizeof(b));
    if (n > 0) {
      budget += n;
      if (data) {
        if (incoming_.size() + n > 2 * MaxPayload || !append(incoming_, b, n)) {
          error("Invalid worker response.");
          return;
        }
      } else {
        if (!append(diagnostics_, b, n)) {
          error("Authentication output is too large.");
          return;
        }
        if (diagnostics_.size() > 16384) {
          Text tail;
          tail.set(diagnostics_.c_str() + diagnostics_.size() - 8192, 8192);
          diagnostics_ = tail;
        }
      }
    } else if (n < 0 && errno == EINTR)
      continue;
    else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      break;
    else {
      closefd(fd);
      break;
    }
  }
}
void Session::pump() {
  if (pid_ < 0)
    return;
  drain(output_, true);
  drain(errors_, false);
  Packet p;
  int parsed = 0;
  for (unsigned n = 0; n < 128 && (parsed = take_packet(incoming_, p)) == 1;
       ++n) {
    if (p.kind == Kind::Ready && !ready_) {
      ready_ = true;
    } else if ((p.kind == Kind::Output || p.kind == Kind::Done) && ready_) {
      if (events.size() >= 512 || !events.push(p)) {
        error("Too many unread worker responses.");
        return;
      }
    } else {
      error("Invalid worker handshake.");
      return;
    }
  }
  if (parsed < 0) {
    error("Malformed worker response.");
    return;
  }
  if (input_ >= 0 && ready_ && sent_ < outgoing_.size()) {
    ssize_t n =
        write(input_, outgoing_.c_str() + sent_, outgoing_.size() - sent_);
    if (n > 0) {
      sent_ += n;
      if (sent_ == outgoing_.size()) {
        outgoing_.clear();
        sent_ = 0;
      }
    } else if (n < 0 && errno != EINTR && errno != EAGAIN &&
               errno != EWOULDBLOCK)
      error("Worker connection closed.");
  }
  int status = 0;
  pid_t got = waitpid(pid_, &status, WNOHANG);
  if (got == pid_ || (got < 0 && errno == ECHILD)) {
    drain(output_, true);
    drain(errors_, false);
    closefd(input_);
    closefd(output_);
    closefd(errors_);
    pid_ = -1;
    if (!closing_ && problem.empty())
      problem.set(ready_
                      ? "Privileged worker exited. Reopen the application to "
                        "authenticate again."
                      : "Authorization was denied, cancelled, or unavailable.");
  } else if (!ready_ && !closing_ && now() - started_ > 90)
    error("Authentication timed out.");
}
void Session::stop() {
  if (closing_)
    return;
  if (ready_ && input_ >= 0) {
    Request q;
    q.op = Op::Quit;
    if (send(q, 0)) { // best effort; EOF also triggers command cleanup
      while (sent_ < outgoing_.size()) {
        ssize_t n =
            write(input_, outgoing_.c_str() + sent_, outgoing_.size() - sent_);
        if (n <= 0)
          break;
        sent_ += n;
      }
    }
  }
  closing_ = true;
  closefd(input_);
  if (pid_ > 0 && !ready_)
    kill(pid_, SIGTERM);
}
} // namespace nc
