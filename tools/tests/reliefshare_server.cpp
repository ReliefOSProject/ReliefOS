// SPDX-License-Identifier: Apache-2.0
#include "../../userland/apps/reliefshare/server.h"
#include <cassert>
#include <cstdio>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <unistd.h>

int main(int argc, char **argv)
{
    assert(argc == 3);
    reliefshare::Server server;
    std::string error;
    if (!server.start({argv[1], "127.0.0.1", 0}, error)) {
        std::cerr << "Server start failed: " << error << '\n';
        return 1;
    }
    int descriptor = open(argv[2], O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    assert(descriptor >= 0);
    FILE *stream = fdopen(descriptor, "w");
    assert(stream);
    std::string connection = "{\"url\":" + reliefshare::json_string(server.address()) +
        ",\"link\":" + reliefshare::json_string(server.private_link()) + "}";
    assert(fwrite(connection.data(), 1, connection.size(), stream) == connection.size());
    assert(!fclose(stream));
    std::string command;
    while (std::getline(std::cin, command) && command != "stop") {
        if (command.compare(0, 7, "cancel ") == 0) server.cancel(command.substr(7));
    }
    server.stop();
    return 0;
}
