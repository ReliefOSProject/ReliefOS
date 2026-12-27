// SPDX-License-Identifier: Apache-2.0
#include "server.h"
#include "web.h"
#include <microhttpd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits>
#include <mutex>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace reliefshare {
namespace {
constexpr size_t PageSize = 100;
constexpr size_t HistorySize = 128;

std::string random_hex(size_t count)
{
    unsigned char bytes[32];
    if (count > sizeof(bytes)) return {};
    size_t done = 0;
    while (done < count) {
        ssize_t result = getrandom(bytes + done, count - done, 0);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return {};
        done += static_cast<size_t>(result);
    }
    static const char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(count * 2);
    for (size_t i = 0; i < count; ++i) {
        result += digits[bytes[i] >> 4];
        result += digits[bytes[i] & 15];
    }
    return result;
}

bool valid_hex(const std::string &text, size_t length)
{
    return text.size() == length &&
        std::all_of(text.begin(), text.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
}

bool valid_utf8(const std::string &text)
{
    for (size_t i = 0; i < text.size();) {
        unsigned char first = text[i++];
        if (first < 0x80) continue;
        unsigned count;
        uint32_t value, minimum;
        if (first >= 0xc2 && first <= 0xdf) {
            count = 1; value = first & 31; minimum = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            count = 2; value = first & 15; minimum = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            count = 3; value = first & 7; minimum = 0x10000;
        } else {
            return false;
        }
        if (count > text.size() - i) return false;
        for (unsigned n = 0; n < count; ++n) {
            unsigned char next = text[i++];
            if ((next & 0xc0) != 0x80) return false;
            value = (value << 6) | (next & 63);
        }
        if (value < minimum || value > 0x10ffff ||
            (value >= 0xd800 && value <= 0xdfff)) return false;
    }
    return true;
}

bool valid_name(const std::string &name, size_t limit)
{
    if (name.empty() || name.front() == '.' || name.size() > limit ||
        !valid_utf8(name)) return false;
    return std::none_of(name.begin(), name.end(), [](unsigned char c) {
        return c < 32 || c == 127 || c == '/' || c == '\\';
    });
}

bool decimal(const std::string &text, uint64_t &value)
{
    if (text.empty()) return false;
    value = 0;
    for (unsigned char c : text) {
        if (c < '0' || c > '9' ||
            value > (std::numeric_limits<uint64_t>::max() - (c - '0')) / 10)
            return false;
        value = value * 10 + c - '0';
    }
    return true;
}

std::string value(MHD_Connection *connection, MHD_ValueKind kind, const char *name)
{
    const char *data = nullptr;
    size_t length = 0;
    if (MHD_lookup_connection_value_n(connection, kind, name, std::strlen(name),
                                      &data, &length) != MHD_YES || !data)
        return {};
    return std::string(data, length);
}

bool same_secret(const std::string &left, const std::string &right)
{
    if (left.size() != right.size()) return false;
    unsigned char difference = 0;
    for (size_t i = 0; i < left.size(); ++i)
        difference |= static_cast<unsigned char>(left[i] ^ right[i]);
    return difference == 0;
}

std::string encoded(const std::string &text)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string result;
    for (unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            result += static_cast<char>(c);
        } else {
            result += '%';
            result += digits[c >> 4];
            result += digits[c & 15];
        }
    }
    return result;
}

std::string collision_name(const std::string &name, unsigned number, size_t limit)
{
    if (!number) return name;
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || name.size() - dot > 32) dot = name.size();
    std::string ending = " (" + std::to_string(number) + ")" + name.substr(dot);
    if (ending.size() >= limit) {
        dot = name.size();
        ending = " (" + std::to_string(number) + ")";
    }
    if (ending.size() >= limit) return {};
    size_t length = std::min(dot, limit - ending.size());
    while (length && length < dot &&
           (static_cast<unsigned char>(name[length]) & 0xc0) == 0x80) --length;
    return name.substr(0, length) + ending;
}

int publish_file(int directory, const std::string &temporary, const std::string &name)
{
    if (syscall(SYS_renameat2, directory, temporary.c_str(),
                directory, name.c_str(), 1U) == 0) return 0;
    if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) return errno;
    if (linkat(directory, temporary.c_str(), directory, name.c_str(), 0) == 0)
        return 0;
    return errno;
}
} // namespace

std::string json_string(const std::string &text)
{
    static const char digits[] = "0123456789abcdef";
    std::string result = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') {
            result += '\\';
            result += static_cast<char>(c);
        } else if (c < 32) {
            result += "\\u00";
            result += digits[c >> 4];
            result += digits[c & 15];
        } else {
            result += static_cast<char>(c);
        }
    }
    return result + "\"";
}

const char *status_code(TransferStatus status)
{
    switch (status) {
    case TransferStatus::Active: return "active";
    case TransferStatus::Finishing: return "finishing";
    case TransferStatus::Complete: return "complete";
    case TransferStatus::Cancelled: return "cancelled";
    case TransferStatus::Failed: return "failed";
    }
    return "failed";
}

std::vector<Address> addresses()
{
    std::vector<Address> result;
    ifaddrs *interfaces = nullptr;
    if (!getifaddrs(&interfaces)) {
        for (auto *entry = interfaces; entry; entry = entry->ifa_next) {
            if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET ||
                !(entry->ifa_flags & IFF_UP) || (entry->ifa_flags & IFF_LOOPBACK))
                continue;
            char ip[INET_ADDRSTRLEN];
            auto *address = reinterpret_cast<sockaddr_in *>(entry->ifa_addr);
            if (inet_ntop(AF_INET, &address->sin_addr, ip, sizeof(ip)))
                result.push_back({entry->ifa_name, ip});
        }
        freeifaddrs(interfaces);
    }
    result.push_back({"lo", "127.0.0.1"});
    return result;
}

struct Server::Impl {
    struct State {
        Transfer record;
        std::atomic<bool> cancelled{false};
        int socket = -1;
        ~State() { if (socket >= 0) close(socket); }
        void cancel() {
            cancelled.store(true);
            if (socket >= 0) shutdown(socket, SHUT_RDWR);
        }
    };
    struct Request {
        Impl *owner;
        std::shared_ptr<State> transfer;
        int file = -1;
        std::string temporary;
        bool answered = false;
        ~Request() {
            if (file >= 0) close(file);
            if (!temporary.empty())
                unlinkat(owner->directory, temporary.c_str(), 0);
        }
    };
    struct Download {
        Impl *owner;
        std::shared_ptr<State> transfer;
        int file;
    };

    MHD_Daemon *daemon = nullptr;
    int directory = -1;
    size_t name_limit = 255;
    std::string host, origin, secret;
    std::atomic<bool> active{false};
    mutable std::mutex mutex;
    std::deque<std::shared_ptr<State>> history;

    MHD_Result respond(Request &request, MHD_Connection *connection, unsigned status,
                       const std::string &body, const char *type = "application/json; charset=utf-8",
                       bool session_cookie = false)
    {
        auto *response = MHD_create_response_from_buffer(
            body.size(), const_cast<char *>(body.data()), MHD_RESPMEM_MUST_COPY);
        if (!response) return MHD_NO;
        MHD_add_response_header(response, "Content-Type", type);
        MHD_add_response_header(response, "Cache-Control", "no-store");
        MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");
        MHD_add_response_header(response, "Referrer-Policy", "no-referrer");
        MHD_add_response_header(response, "Content-Security-Policy",
            "default-src 'none'; script-src 'self'; style-src 'self'; "
            "connect-src 'self'; img-src 'self' data:; base-uri 'none'; "
            "frame-ancestors 'none'; form-action 'self'");
        if (session_cookie) {
            std::string cookie = "reliefshare=" + secret + "; Path=/; HttpOnly; SameSite=Strict";
            MHD_add_response_header(response, "Set-Cookie", cookie.c_str());
        }
        request.answered = true;
        MHD_Result result = MHD_queue_response(connection, status, response);
        MHD_destroy_response(response);
        return result;
    }

    MHD_Result error(Request &request, MHD_Connection *connection, unsigned status,
                     const char *code, int number = 0)
    {
        return respond(request, connection, status,
            "{\"error\":" + json_string(code) + ",\"errno\":" + std::to_string(number) + "}");
    }

    bool authorized(MHD_Connection *connection, bool download)
    {
        std::string authorization = value(connection, MHD_HEADER_KIND, "Authorization");
        if (same_secret(authorization, "Bearer " + secret)) return true;
        return download && same_secret(value(connection, MHD_COOKIE_KIND, "reliefshare"), secret);
    }

    void terminal(const std::shared_ptr<State> &state, TransferStatus status, int number = 0)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (state->record.status == TransferStatus::Active ||
            state->record.status == TransferStatus::Finishing) {
            state->record.status = status;
            state->record.error = number;
        }
    }

    std::shared_ptr<State> begin(const std::string &id, const std::string &name,
                                  bool upload, uint64_t total, MHD_Connection *connection)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto &entry : history)
            if (entry->record.id == id) return {};
        if (history.size() >= HistorySize) {
            auto old = std::find_if(history.begin(), history.end(), [](const auto &entry) {
                return entry->record.status != TransferStatus::Active &&
                    entry->record.status != TransferStatus::Finishing;
            });
            if (old != history.end()) history.erase(old);
        }
        auto state = std::make_shared<State>();
        const auto *info = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_CONNECTION_FD);
        if (!info) return {};
        // A duplicate keeps cancellation tied to this socket until completion.
        state->socket = fcntl(info->connect_fd, F_DUPFD_CLOEXEC, 0);
        if (state->socket < 0) return {};
        state->record.id = id;
        state->record.name = name;
        state->record.upload = upload;
        state->record.total = total;
        history.push_back(state);
        return state;
    }

    void progress(const std::shared_ptr<State> &state, uint64_t position)
    {
        std::lock_guard<std::mutex> lock(mutex);
        state->record.bytes = std::max(state->record.bytes, position);
    }

    MHD_Result begin_upload(Request &request, MHD_Connection *connection)
    {
        std::string name = value(connection, MHD_GET_ARGUMENT_KIND, "name");
        std::string id = value(connection, MHD_GET_ARGUMENT_KIND, "id");
        if (id.empty()) id = random_hex(12);
        uint64_t size;
        if (!valid_name(name, name_limit) || !valid_hex(id, 24))
            return error(request, connection, 400, "name");
        if (!decimal(value(connection, MHD_HEADER_KIND, "Content-Length"), size))
            return error(request, connection, 411, "length");
        if (size > static_cast<uint64_t>(std::numeric_limits<off_t>::max()))
            return error(request, connection, 413, "length");
        struct statvfs space{};
        if (!fstatvfs(directory, &space) && space.f_frsize &&
            size / space.f_frsize + (size % space.f_frsize != 0) > space.f_bavail)
            return error(request, connection, 507, "disk-full", ENOSPC);
        request.transfer = begin(id, name, true, size, connection);
        if (!request.transfer) return error(request, connection, 409, "conflict", EEXIST);
        std::string random = random_hex(16);
        if (random.empty()) {
            terminal(request.transfer, TransferStatus::Failed, EIO);
            return error(request, connection, 500, "random", EIO);
        }
        std::string temporary = ".reliefshare-" + random + ".part";
        request.file = openat(directory, temporary.c_str(),
            O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (request.file < 0) {
            int number = errno;
            terminal(request.transfer, TransferStatus::Failed, number);
            return error(request, connection, 507, "io", number);
        }
        request.temporary = temporary;
        return MHD_YES;
    }

    MHD_Result upload(Request &request, MHD_Connection *connection,
                      const char *data, size_t *length)
    {
        auto state = request.transfer;
        if (state->cancelled.load()) {
            *length = 0;
            terminal(state, TransferStatus::Cancelled);
            return error(request, connection, 409, "cancelled");
        }
        if (*length) {
            uint64_t position;
            {
                std::lock_guard<std::mutex> lock(mutex);
                position = state->record.bytes;
                if (*length > state->record.total - position) {
                    *length = 0;
                    state->record.status = TransferStatus::Failed;
                    state->record.error = EFBIG;
                    return error(request, connection, 413, "length", EFBIG);
                }
            }
            size_t done = 0;
            while (done < *length) {
                ssize_t written = write(request.file, data + done, *length - done);
                if (written < 0 && errno == EINTR) continue;
                if (written <= 0) {
                    int number = written < 0 ? errno : EIO;
                    *length = 0;
                    terminal(state, TransferStatus::Failed, number);
                    return error(request, connection, 507, "io", number);
                }
                done += static_cast<size_t>(written);
            }
            progress(state, position + done);
            *length = 0;
            return MHD_YES;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (state->record.bytes != state->record.total) {
                state->record.status = TransferStatus::Failed;
                state->record.error = EIO;
                return error(request, connection, 400, "length", EIO);
            }
        }
        if (fsync(request.file)) {
            int number = errno;
            terminal(state, TransferStatus::Failed, number);
            return error(request, connection, 507, "io", number);
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (state->cancelled.load()) {
                state->record.status = TransferStatus::Cancelled;
                return error(request, connection, 409, "cancelled");
            }
            state->record.status = TransferStatus::Finishing;
        }
        std::string name = state->record.name;
        int number = EEXIST;
        for (unsigned attempt = 0; attempt < 10000; ++attempt) {
            std::string candidate = collision_name(name, attempt, name_limit);
            if (candidate.empty()) {
                number = ENAMETOOLONG;
                break;
            }
            number = publish_file(directory, request.temporary, candidate);
            if (!number) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    state->record.name = candidate;
                    state->record.status = TransferStatus::Complete;
                }
                return respond(request, connection, 201, "{\"name\":" + json_string(candidate) + "}");
            }
            if (number != EEXIST) break;
        }
        terminal(state, TransferStatus::Failed, number);
        return error(request, connection, 507, "io", number);
    }

    static ssize_t read_download(void *closure, uint64_t position, char *buffer, size_t maximum)
    {
        auto &download = *static_cast<Download *>(closure);
        if (download.transfer->cancelled.load()) {
            download.owner->terminal(download.transfer, TransferStatus::Cancelled);
            return MHD_CONTENT_READER_END_WITH_ERROR;
        }
        uint64_t total = download.transfer->record.total;
        if (position >= total) return MHD_CONTENT_READER_END_OF_STREAM;
        maximum = static_cast<size_t>(std::min<uint64_t>(maximum, total - position));
        ssize_t count;
        do {
            count = pread(download.file, buffer, maximum, static_cast<off_t>(position));
        } while (count < 0 && errno == EINTR);
        if (count > 0) {
            download.owner->progress(download.transfer, position + static_cast<uint64_t>(count));
            return count;
        }
        if (count < 0) {
            download.owner->terminal(download.transfer, TransferStatus::Failed, errno);
            return MHD_CONTENT_READER_END_WITH_ERROR;
        }
        download.owner->terminal(download.transfer, TransferStatus::Failed, EIO);
        return MHD_CONTENT_READER_END_WITH_ERROR;
    }

    static void free_download(void *closure)
    {
        auto *download = static_cast<Download *>(closure);
        close(download->file);
        delete download;
    }

    MHD_Result download(Request &request, MHD_Connection *connection)
    {
        std::string name = value(connection, MHD_GET_ARGUMENT_KIND, "name");
        std::string id = value(connection, MHD_GET_ARGUMENT_KIND, "id");
        if (id.empty()) id = random_hex(12);
        if (!valid_name(name, name_limit) || !valid_hex(id, 24))
            return error(request, connection, 400, "name");
        int file = openat(directory, name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        struct stat info{};
        if (file < 0) return error(request, connection, 404, "file", errno);
        if (fstat(file, &info) || !S_ISREG(info.st_mode) || info.st_size < 0) {
            close(file);
            return error(request, connection, 404, "file");
        }
        request.transfer = begin(id, name, false, static_cast<uint64_t>(info.st_size), connection);
        if (!request.transfer) {
            close(file);
            return error(request, connection, 409, "conflict", EEXIST);
        }
        auto *reader = new Download{this, request.transfer, file};
        auto *response = MHD_create_response_from_callback(
            static_cast<uint64_t>(info.st_size), 32768, read_download, reader, free_download);
        if (!response) {
            free_download(reader);
            terminal(request.transfer, TransferStatus::Failed, ENOMEM);
            return MHD_NO;
        }
        std::string disposition = "attachment; filename=\"download\"; filename*=UTF-8''" + encoded(name);
        MHD_add_response_header(response, "Content-Type", "application/octet-stream");
        MHD_add_response_header(response, "Content-Disposition", disposition.c_str());
        MHD_add_response_header(response, "Cache-Control", "no-store");
        MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");
        request.answered = true;
        auto result = MHD_queue_response(connection, 200, response);
        MHD_destroy_response(response);
        return result;
    }

    MHD_Result files(Request &request, MHD_Connection *connection)
    {
        uint64_t offset = 0;
        std::string parameter = value(connection, MHD_GET_ARGUMENT_KIND, "offset");
        if (!parameter.empty() && !decimal(parameter, offset))
            return error(request, connection, 400, "offset");
        int descriptor = openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (descriptor < 0) return error(request, connection, 500, "io", errno);
        DIR *stream = fdopendir(descriptor);
        if (!stream) {
            int number = errno;
            close(descriptor);
            return error(request, connection, 500, "io", number);
        }
        std::string body = "{\"files\":[";
        size_t count = 0;
        uint64_t skipped = 0;
        bool more = false;
        int read_error = 0;
        for (;;) {
            errno = 0;
            dirent *entry = readdir(stream);
            if (!entry) {
                read_error = errno;
                break;
            }
            std::string name = entry->d_name;
            struct stat info{};
            if (!valid_name(name, name_limit) ||
                fstatat(directory, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) ||
                !S_ISREG(info.st_mode) || info.st_size < 0) continue;
            if (skipped < offset) {
                ++skipped;
                continue;
            }
            if (count == PageSize) {
                more = true;
                break;
            }
            if (count++) body += ',';
            body += "{\"name\":" + json_string(name) +
                ",\"size\":" + std::to_string(info.st_size) + "}";
        }
        closedir(stream);
        if (read_error) return error(request, connection, 500, "io", read_error);
        body += "],\"more\":" + std::string(more ? "true" : "false") + "}";
        return respond(request, connection, 200, body);
    }

    MHD_Result transfer_list(Request &request, MHD_Connection *connection)
    {
        std::string body = "{\"transfers\":[";
        std::lock_guard<std::mutex> lock(mutex);
        bool first = true;
        for (const auto &state : history) {
            const Transfer &entry = state->record;
            if (!first) body += ',';
            first = false;
            body += "{\"id\":" + json_string(entry.id) + ",\"name\":" + json_string(entry.name) +
                ",\"upload\":" + (entry.upload ? "true" : "false") +
                ",\"bytes\":" + std::to_string(entry.bytes) +
                ",\"total\":" + std::to_string(entry.total) +
                ",\"status\":" + json_string(status_code(entry.status)) +
                ",\"errno\":" + std::to_string(entry.error) + "}";
        }
        return respond(request, connection, 200, body + "]}");
    }

    static MHD_Result access(void *closure, MHD_Connection *connection, const char *url,
                             const char *method, const char *, const char *data,
                             size_t *length, void **context)
    {
        auto &self = *static_cast<Impl *>(closure);
        if (!self.active.load()) return MHD_NO;
        std::string path = url;
        std::string verb = method;
        if (!*context) {
            auto *request = new Request{&self, {}, -1, {}, false};
            *context = request;
            std::string host = value(connection, MHD_HEADER_KIND, "Host");
            std::string origin = value(connection, MHD_HEADER_KIND, "Origin");
            if (host != self.host || (!origin.empty() && origin != self.origin))
                return self.error(*request, connection, 403, "origin");
            bool api = path.compare(0, 5, "/api/") == 0;
            if (api && !self.authorized(connection, path == "/api/download" && verb == "GET"))
                return self.error(*request, connection, 401, "unauthorized");
            if (path == "/api/upload" && verb == "PUT")
                return self.begin_upload(*request, connection);
            return MHD_YES;
        }
        auto &request = *static_cast<Request *>(*context);
        if (request.answered) {
            *length = 0;
            return MHD_YES;
        }
        if (path == "/api/upload" && verb == "PUT")
            return self.upload(request, connection, data, length);
        if (*length) {
            *length = 0;
            return self.error(request, connection, 400, "body");
        }
        if (verb == "POST" && path == "/api/session")
            return self.respond(request, connection, 200, "{}", "application/json", true);
        if (verb == "POST" && path == "/api/cancel") {
            std::string id = value(connection, MHD_GET_ARGUMENT_KIND, "id");
            bool cancelled = false;
            {
                std::lock_guard<std::mutex> lock(self.mutex);
                for (const auto &state : self.history) {
                    if (state->record.id == id && state->record.status == TransferStatus::Active) {
                        state->cancel();
                        cancelled = true;
                    }
                }
            }
            return self.respond(request, connection, cancelled ? 200 : 409,
                std::string("{\"cancelled\":") + (cancelled ? "true}" : "false}"));
        }
        if (verb == "GET" && path == "/api/files") return self.files(request, connection);
        if (verb == "GET" && path == "/api/transfers") return self.transfer_list(request, connection);
        if (verb == "GET" && path == "/api/download") return self.download(request, connection);
        if (verb == "GET" || verb == "HEAD") {
            Asset asset = web_asset(path);
            if (asset.body) return self.respond(request, connection, 200,
                std::string(asset.body, asset.size), asset.type);
        }
        return self.error(request, connection, 404, "route");
    }

    static void complete(void *, MHD_Connection *, void **context,
                         MHD_RequestTerminationCode reason)
    {
        auto *request = static_cast<Request *>(*context);
        if (!request) return;
        if (request->transfer) {
            auto &owner = *request->owner;
            std::lock_guard<std::mutex> lock(owner.mutex);
            if (request->transfer->socket >= 0) {
                close(request->transfer->socket);
                request->transfer->socket = -1;
            }
            auto &record = request->transfer->record;
            if (record.status == TransferStatus::Active) {
                if (!record.upload && reason == MHD_REQUEST_TERMINATED_COMPLETED_OK &&
                    record.bytes == record.total)
                    record.status = TransferStatus::Complete;
                else
                    record.status = TransferStatus::Cancelled;
            }
        }
        delete request;
        *context = nullptr;
    }
};

Server::Server() : impl_(new Impl) {}
Server::~Server() { stop(); }

bool Server::start(const Options &options, std::string &error)
{
    if (impl_->daemon) {
        error = std::strerror(EBUSY);
        return false;
    }
    sockaddr_in bind_address{};
    bind_address.sin_family = AF_INET;
    bind_address.sin_port = htons(options.port);
    if (inet_pton(AF_INET, options.address.c_str(), &bind_address.sin_addr) != 1) {
        error = std::strerror(EINVAL);
        return false;
    }
    if (mkdir(options.directory.c_str(), 0700) && errno != EEXIST) {
        error = std::strerror(errno);
        return false;
    }
    impl_->directory = open(options.directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (impl_->directory < 0) {
        error = std::strerror(errno);
        return false;
    }
    impl_->secret = random_hex(32);
    if (impl_->secret.empty()) {
        error = std::strerror(EIO);
        close(impl_->directory);
        impl_->directory = -1;
        return false;
    }
    long name_limit = fpathconf(impl_->directory, _PC_NAME_MAX);
    impl_->name_limit = name_limit > 0 ? static_cast<size_t>(name_limit) : 255;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->history.clear();
    }
    impl_->daemon = MHD_start_daemon(
        MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_THREAD_PER_CONNECTION,
        options.port, nullptr, nullptr, Impl::access, impl_.get(),
        MHD_OPTION_SOCK_ADDR, &bind_address,
        MHD_OPTION_CONNECTION_LIMIT, static_cast<unsigned>(16),
        MHD_OPTION_CONNECTION_TIMEOUT, static_cast<unsigned>(30),
        MHD_OPTION_CONNECTION_MEMORY_LIMIT, static_cast<size_t>(65536),
        MHD_OPTION_NOTIFY_COMPLETED, Impl::complete, impl_.get(), MHD_OPTION_END);
    if (!impl_->daemon) {
        error = std::strerror(errno ? errno : EADDRINUSE);
        close(impl_->directory);
        impl_->directory = -1;
        return false;
    }
    const auto *information = MHD_get_daemon_info(impl_->daemon, MHD_DAEMON_INFO_BIND_PORT);
    if (!information || !information->port) {
        error = std::strerror(EIO);
        stop();
        return false;
    }
    impl_->host = options.address + ":" + std::to_string(information->port);
    impl_->origin = "http://" + impl_->host;
    impl_->active.store(true);
    return true;
}

void Server::stop()
{
    impl_->active.store(false);
    if (impl_->daemon) {
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            for (const auto &state : impl_->history)
                state->cancel();
        }
        MHD_stop_daemon(impl_->daemon);
        impl_->daemon = nullptr;
    }
    if (impl_->directory >= 0) {
        close(impl_->directory);
        impl_->directory = -1;
    }
    impl_->secret.clear();
}

bool Server::running() const { return impl_->active.load(); }
std::string Server::address() const { return impl_->origin; }
std::string Server::private_link() const { return impl_->origin + "/#" + impl_->secret; }

std::vector<Transfer> Server::transfers() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<Transfer> result;
    for (const auto &entry : impl_->history) result.push_back(entry->record);
    return result;
}

bool Server::cancel(const std::string &id)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (const auto &entry : impl_->history) {
        if (entry->record.id == id && entry->record.status == TransferStatus::Active) {
            entry->cancel();
            return true;
        }
    }
    return false;
}
} // namespace reliefshare
