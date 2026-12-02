/* SPDX-License-Identifier: Apache-2.0 */
#include "wire.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

/* This is a single request, not a general command runner or a root GUI.
 * The backend rescans the actual disk and checks the supplied identity. */
int main(int argc, char **argv)
{
    bool inspect = argc == 2 && !strcmp(argv[1], "inspect");
    if (geteuid() || argc != 2 || (!inspect && strcmp(argv[1], "modify"))) return 2;
    dm::WireRequest wire{};
    size_t got = 0;
    while (got < sizeof(wire)) {
        ssize_t n = read(STDIN_FILENO, reinterpret_cast<char *>(&wire) + got, sizeof(wire) - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 2;
        got += static_cast<size_t>(n);
    }
    dm::Request request{};
    if (!dm::decode(wire, inspect, request)) return 2;
    // Formatter diagnostics are not part of the binary transport.
    int reply_fd = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    if (reply_fd < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return 1;
    dm::Reply reply{};
    dm::perform_request(request, reply);
    reply.magic = dm::ReplyMagic;
    size_t sent = 0;
    while (sent < sizeof(reply)) {
        ssize_t n = write(reply_fd, reinterpret_cast<const char *>(&reply) + sent, sizeof(reply) - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 1;
        sent += static_cast<size_t>(n);
    }
    return 0;
}
