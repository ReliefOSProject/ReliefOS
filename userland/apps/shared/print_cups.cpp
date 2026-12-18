#include "print_cups.h"

#include <cups/cups.h>
#include <cups/pwg.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <libintl.h>
#include <memory>
#include <strings.h>
#include <thread>

#define T(text) gettext(text)

namespace office_print {
namespace {
constexpr int ConnectMillis = 5000;
constexpr double PointsPerHundredthMm = 72.0 / 2540.0;
using Http = std::unique_ptr<http_t, decltype(&httpClose)>;
using Ipp = std::unique_ptr<ipp_t, decltype(&ippDelete)>;
using Info = std::unique_ptr<cups_dinfo_t, decltype(&cupsFreeDestInfo)>;

void free_dest(cups_dest_t *dest) { cupsFreeDests(1, dest); }
using Dest = std::unique_ptr<cups_dest_t, decltype(&free_dest)>;

const char *no_password(const char *, http_t *, const char *, const char *, void *) { return nullptr; }

std::string cups_error(const char *message) {
    const char *detail = cupsLastErrorString();
    return detail && *detail ? std::string(message) + "\n" + detail : message;
}

Http scheduler() {
    cupsSetPasswordCB2(no_password, nullptr);
    Http http(httpConnect2(cupsServer(), ippPort(), nullptr, AF_UNSPEC, cupsEncryption(),
                           1, ConnectMillis, nullptr), httpClose);
    if (http) httpSetTimeout(http.get(), 15, nullptr, nullptr);
    return http;
}

const char *option(const cups_dest_t *dest, const char *name) {
    const char *value = cupsGetOption(name, dest->num_options, dest->options);
    return value ? value : "";
}

struct IppAddress {
    char scheme[16], user[512], host[256], resource[HTTP_MAX_URI];
    int port;

    bool parse(const char *uri, http_uri_coding_t coding = HTTP_URI_CODING_NONE) {
        return httpSeparateURI(coding, uri, scheme, sizeof(scheme), user, sizeof(user),
                               host, sizeof(host), &port, resource, sizeof(resource)) == HTTP_URI_STATUS_OK;
    }

    bool matches(const char *uri) const {
        IppAddress other;
        // CUPS can reassemble the URI with an explicit default port.
        return other.parse(uri) && !*other.user && port == other.port &&
               !std::strcmp(scheme, other.scheme) && !::strcasecmp(host, other.host) &&
               !std::strcmp(resource, other.resource);
    }
};

Destination describe(cups_dest_t *dest) {
    Destination value;
    value.name = dest->name;
    if (dest->instance) value.instance = dest->instance;
    value.is_default = dest->is_default != 0;
    value.device_uri = option(dest, "device-uri");
    value.label = option(dest, "printer-info");
    if (value.label.empty()) value.label = value.name;
    if (value.label != value.name) value.label += " (" + value.name + ")";
    if (!value.instance.empty()) value.label += "/" + value.instance;
    return value;
}

int collect(void *data, unsigned flags, cups_dest_t *dest) {
    if (!dest || !dest->name) return 1;
    auto &list = *static_cast<std::vector<Destination> *>(data);
    auto found = std::find_if(list.begin(), list.end(), [dest](const Destination &entry) {
        return entry.name == dest->name && entry.instance == (dest->instance ? dest->instance : "");
    });
    if (flags & CUPS_DEST_FLAGS_REMOVED) {
        if (found != list.end()) list.erase(found);
    } else if (found == list.end()) {
        list.push_back(describe(dest));
    } else {
        *found = describe(dest);
    }
    return 1;
}

struct Connection {
    Dest dest{nullptr, free_dest};
    Http http{nullptr, httpClose};
    Info info{nullptr, cupsFreeDestInfo};

    bool open(const Destination &value, std::string &error) {
        Http server = scheduler();
        if (!server) {
            error = cups_error(T("Could not connect to the CUPS print service."));
            return false;
        }
        dest.reset(cupsGetNamedDest(server.get(), value.name.c_str(),
                                   value.instance.empty() ? nullptr : value.instance.c_str()));
        if (!dest && value.instance.empty() && !value.device_uri.empty()) {
            dest.reset(cupsGetDestWithURI(value.name.c_str(), value.device_uri.c_str()));
        }
        if (dest) {
            char resource[1024];
            // CUPS creates a local driverless queue for discovered devices. The
            // scheduler can then convert PDF to a format the device accepts.
            http.reset(cupsConnectDest(dest.get(), CUPS_DEST_FLAGS_NONE, ConnectMillis, nullptr,
                                       resource, sizeof(resource), nullptr, nullptr));
            if (http) {
                httpSetTimeout(http.get(), 30, nullptr, nullptr);
                info.reset(cupsCopyDestInfo(http.get(), dest.get()));
            }
        }
        if (!info) {
            error = cups_error(T("Could not open the selected printer."));
            return false;
        }
        return true;
    }

    ipp_attribute_t *supported(const char *name) const {
        return cupsFindDestSupported(http.get(), dest.get(), info.get(), name);
    }

    std::string default_string(const char *name) const {
        const char *preferred = option(dest.get(), name);
        if (*preferred) return preferred;
        auto *attribute = cupsFindDestDefault(http.get(), dest.get(), info.get(), name);
        const char *value = attribute ? ippGetString(attribute, 0, nullptr) : nullptr;
        return value ? value : "";
    }
};

std::vector<std::string> keywords(ipp_attribute_t *attr) {
    std::vector<std::string> output;
    for (int index = 0, count = attr ? ippGetCount(attr) : 0; index < count; ++index) {
        if (const char *value = ippGetString(attr, index, nullptr)) output.emplace_back(value);
    }
    return output;
}

} // namespace

std::vector<Destination> find_printers(std::string &error) {
    error.clear();
    std::vector<Destination> result;
    Http http = scheduler();
    if (!http) {
        error = cups_error(T("Could not connect to the CUPS print service."));
        return result;
    }
    // libcups reports configured queues before it starts DNS-SD discovery.
    // Keep them usable if the network discovery service is unavailable.
    if (!cupsEnumDests(CUPS_DEST_FLAGS_NONE, 2000, nullptr, 0, 0, collect, &result) && result.empty()) {
        error = cups_error(T("Could not discover printers."));
    }
    std::stable_sort(result.begin(), result.end(), [](const Destination &a, const Destination &b) {
        if (a.is_default != b.is_default) return a.is_default;
        return a.label < b.label;
    });
    return result;
}

bool add_ipp_printer(const std::string &uri, Destination &printer, std::string &error) {
    error.clear();
    IppAddress address;
    if (uri.size() >= HTTP_MAX_URI || uri.find('\0') != std::string::npos ||
        uri.find_first_of(" \t\r\n#") != std::string::npos || !address.parse(uri.c_str()) ||
        (std::strcmp(address.scheme, "ipp") && std::strcmp(address.scheme, "ipps")) ||
        *address.user || !*address.host || address.port < 1 || address.port > 65535 || address.resource[0] != '/') {
        error = T("Enter a printer address such as ipp://printer.local/ipp/print.");
        return false;
    }
    Http http = scheduler();
    if (!http) {
        error = cups_error(T("Could not connect to the CUPS print service."));
        return false;
    }

    // Use a stable queue name so opening the same address does not create duplicates.
    std::uint64_t hash = UINT64_C(14695981039346656037);
    for (unsigned char ch : uri) hash = (hash ^ ch) * UINT64_C(1099511628211);
    char name[40];
    // CUPS normalizes punctuation in temporary queue names to underscores.
    std::snprintf(name, sizeof(name), "ReliefOffice_%016llx", static_cast<unsigned long long>(hash));
    std::string queue_name = name;
    Dest existing(cupsGetNamedDest(http.get(), name, nullptr), free_dest);
    if (existing && !address.matches(option(existing.get(), "device-uri"))) {
        error = T("A print queue with this name already exists.");
        return false;
    }
    if (!existing) {
        ipp_t *request = ippNewRequest(IPP_OP_CUPS_CREATE_LOCAL_PRINTER);
        ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr, "ipp://localhost/");
        ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", nullptr, cupsUser());
        ippAddString(request, IPP_TAG_PRINTER, IPP_TAG_NAME, "printer-name", nullptr, name);
        ippAddString(request, IPP_TAG_PRINTER, IPP_TAG_URI, "device-uri", nullptr, uri.c_str());
        Ipp response(cupsDoRequest(http.get(), request, "/"), ippDelete);
        if (!response || ippGetStatusCode(response.get()) >= IPP_STATUS_ERROR_BAD_REQUEST) {
            error = cups_error(T("CUPS could not create a temporary IPP printer queue."));
            // Older schedulers can reject a simultaneous request for a queue
            // that another client just created.
            if (!response || ippGetStatusCode(response.get()) != IPP_STATUS_ERROR_NOT_POSSIBLE) return false;
            existing.reset(cupsGetNamedDest(http.get(), name, nullptr));
            if (!existing || !address.matches(option(existing.get(), "device-uri"))) return false;
        } else {
            // The scheduler can reuse a different queue for this device URI.
            auto *attribute = ippFindAttribute(response.get(), "printer-uri-supported", IPP_TAG_URI);
            const char *queue_uri = attribute ? ippGetString(attribute, 0, nullptr) : nullptr;
            constexpr char prefix[] = "/printers/";
            IppAddress queue_address;
            if (queue_uri && queue_address.parse(queue_uri, HTTP_URI_CODING_ALL) &&
                !std::strncmp(queue_address.resource, prefix, sizeof(prefix) - 1)) {
                const char *returned_name = queue_address.resource + sizeof(prefix) - 1;
                if (*returned_name && !std::strchr(returned_name, '/')) queue_name = returned_name;
            }
        }
    }

    // CUPS probes the printer asynchronously after creating the queue.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    do {
        Dest dest(cupsGetNamedDest(http.get(), queue_name.c_str(), nullptr), free_dest);
        if (dest && !std::strcmp(option(dest.get(), "printer-is-accepting-jobs"), "true")) {
            printer = describe(dest.get());
            if (queue_name == name) printer.label = uri;
            error.clear();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    } while (std::chrono::steady_clock::now() < deadline);
    error = T("The IPP printer did not become ready. Check its address and network connection.");
    return false;
}

bool get_printer_options(const Destination &printer, PrinterOptions &output, std::string &error) {
    error.clear();
    Connection connection;
    if (!connection.open(printer, error)) return false;
    auto *http = connection.http.get();
    auto *dest = connection.dest.get();
    auto *info = connection.info.get();
    constexpr unsigned flags = CUPS_MEDIA_FLAGS_DEFAULT;
    const int count = cupsGetDestMediaCount(http, dest, info, flags);
    PrinterOptions result;
    for (int index = 0; index < count; ++index) {
        cups_size_t size{};
        if (!cupsGetDestMediaByIndex(http, dest, info, index, flags, &size) ||
            !size.media[0] || size.width <= 0 || size.length <= 0 ||
            std::any_of(result.media.begin(), result.media.end(), [&size](const PaperSize &media) {
                return media.name == size.media;
            })) continue;
        const auto *standard = pwgMediaForPWG(size.media);
        const char *label = standard && standard->ppd ? standard->ppd : size.media;
        const double unit = PointsPerHundredthMm;
        result.media.push_back({size.media, label,
                               {size.width * unit, size.length * unit, std::max(0, size.left) * unit,
                                std::max(0, size.top) * unit, std::max(0, size.right) * unit,
                                std::max(0, size.bottom) * unit}});
    }
    cups_size_t default_size{};
    result.default_media = connection.default_string("media");
    const bool default_listed = std::any_of(result.media.begin(), result.media.end(), [&result](const PaperSize &media) {
        return media.name == result.default_media;
    });
    if (!default_listed &&
        ((!result.default_media.empty() &&
          cupsGetDestMediaByName(http, dest, info, result.default_media.c_str(), CUPS_MEDIA_FLAGS_EXACT, &default_size)) ||
         cupsGetDestMediaDefault(http, dest, info, flags, &default_size))) {
        result.default_media = default_size.media;
    }
    result.sides = keywords(connection.supported("sides"));
    result.colors = keywords(connection.supported("print-color-mode"));
    result.default_sides = connection.default_string("sides");
    result.default_color = connection.default_string("print-color-mode");
    if (auto *copies = connection.supported("copies")) {
        int upper = 1;
        const int lower = ippGetRange(copies, 0, &upper);
        if (lower >= 1 && upper >= lower) {
            result.min_copies = lower;
            result.max_copies = upper;
        }
    }
    int default_copies = 1;
    const char *preferred = option(dest, "copies");
    if (*preferred) {
        char *end = nullptr;
        const long value = std::strtol(preferred, &end, 10);
        if (end && !*end && value >= result.min_copies && value <= result.max_copies)
            default_copies = static_cast<int>(value);
    } else if (auto *copies = cupsFindDestDefault(http, dest, info, "copies")) {
        default_copies = ippGetInteger(copies, 0);
    }
    result.default_copies = std::clamp(default_copies, result.min_copies, result.max_copies);
    output = std::move(result);
    return true;
}

int queue_pdf(const Destination &printer, const char *title, const JobOptions &settings, FILE *pdf,
              std::string &error) {
    error.clear();
    if (!pdf || std::fseek(pdf, 0, SEEK_SET) != 0) {
        error = T("Could not read the temporary print document.");
        return 0;
    }
    Connection connection;
    if (!connection.open(printer, error)) return 0;
    auto *http = connection.http.get();
    auto *dest = connection.dest.get();
    auto *info = connection.info.get();
    cups_option_t *options = nullptr;
    int count = 0;
    auto add = [&count, &options](const char *key, const std::string &value) {
        if (!value.empty()) count = cupsAddOption(key, value.c_str(), count, &options);
    };
    if (!settings.media.empty()) {
        constexpr unsigned flags = CUPS_MEDIA_FLAGS_DEFAULT;
        const int media_count = cupsGetDestMediaCount(http, dest, info, flags);
        cups_size_t size{};
        int index = 0;
        for (; index < media_count; ++index) {
            if (cupsGetDestMediaByIndex(http, dest, info, index, flags, &size) && settings.media == size.media)
                break;
        }
        if (index >= media_count) {
            error = T("Invalid print document or paper size.");
            return 0;
        }
        // The media database key can include source, type or borderless
        // margins. IPP sends those settings as a media-col collection.
        if (connection.supported("media-col"))
            count = cupsAddDestMediaOptions(http, dest, info, flags, &size, count, &options);
        // CUPS 2.x also uses the named size when supplying legacy PPD filter
        // options and would otherwise supply a conflicting queue default.
        const auto *standard = pwgMediaForSize(size.width, size.length);
        add("media", standard ? standard->pwg : size.media);
    }
    add("sides", settings.sides);
    add("print-color-mode", settings.color);
    if (connection.supported("copies")) add("copies", std::to_string(settings.copies));
    if (connection.supported("number-up")) add("number-up", "1");
    if (cupsCheckDestSupported(http, dest, info, "print-scaling", "none")) add("print-scaling", "none");
    int job = 0;
    const ipp_status_t created = cupsCreateDestJob(http, dest, info, &job, title, count, options);
    cupsFreeOptions(count, options);
    if (created >= IPP_STATUS_ERROR_BAD_REQUEST || job <= 0) {
        error = cups_error(T("CUPS refused the print job."));
        return 0;
    }
    if (cupsStartDestDocument(http, dest, info, job, title, CUPS_FORMAT_PDF, 0, nullptr, 1) ==
        HTTP_STATUS_CONTINUE) {
        char buffer[32768];
        size_t length;
        while ((length = std::fread(buffer, 1, sizeof(buffer), pdf)) != 0) {
            if (cupsWriteRequestData(http, buffer, length) != HTTP_STATUS_CONTINUE) break;
        }
        const bool read_ok = !std::ferror(pdf) && length == 0;
        if (read_ok && cupsFinishDestDocument(http, dest, info) < IPP_STATUS_ERROR_BAD_REQUEST) return job;
        error = read_ok ? cups_error(T("CUPS could not finish submitting the document.")) :
                (std::ferror(pdf) ? T("Could not read the temporary print document.") :
                 cups_error(T("CUPS could not receive the document.")));
    } else {
        error = cups_error(T("CUPS could not start receiving the document."));
    }
    // Never reuse a connection that may still contain a partial Send-Document.
    connection.http.reset();
    Connection cancel;
    std::string ignored;
    if (cancel.open(printer, ignored)) cupsCancelDestJob(cancel.http.get(), cancel.dest.get(), job);
    return 0;
}

} // namespace office_print
