// SPDX-License-Identifier: Apache-2.0
#ifndef RELIEFOS_RELIEFSHARE_SERVER_H
#define RELIEFOS_RELIEFSHARE_SERVER_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace reliefshare {

enum class TransferStatus { Active, Finishing, Complete, Cancelled, Failed };

struct Transfer {
    std::string id;
    std::string name;
    bool upload = false;
    uint64_t bytes = 0;
    uint64_t total = 0;
    TransferStatus status = TransferStatus::Active;
    int error = 0;
};

struct Address {
    std::string interface;
    std::string ip;
};

struct Options {
    std::string directory;
    std::string address;
    uint16_t port = 0;
};

std::vector<Address> addresses();
const char *status_code(TransferStatus status);
std::string json_string(const std::string &text);

class Server {
public:
    Server();
    ~Server();
    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    bool start(const Options &options, std::string &error);
    void stop();
    bool running() const;
    std::string address() const;
    std::string private_link() const;
    std::vector<Transfer> transfers() const;
    bool cancel(const std::string &id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace reliefshare
#endif
