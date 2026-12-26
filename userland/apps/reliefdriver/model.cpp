// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace rd {
std::string read_text(const std::string &path, size_t limit) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {};
    std::string text;
    char buffer[4096];
    while (text.size() < limit) {
        ssize_t count = read(fd, buffer, std::min(sizeof(buffer), limit - text.size()));
        if (count > 0) text.append(buffer, static_cast<size_t>(count));
        else if (count < 0 && errno == EINTR) continue;
        else break;
    }
    close(fd);
    // Kernel text and device strings may contain embedded control bytes.
    for (char &ch : text)
        if ((static_cast<unsigned char>(ch) < 32 && ch != '\n' && ch != '\t') || ch == 127) ch = ' ';
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
}
std::string canonical(const std::string &path) {
    char *resolved = realpath(path.c_str(), nullptr);
    if (!resolved) return {};
    std::string result(resolved);
    free(resolved);
    return result;
}
std::string leaf(const std::string &path) {
    const auto slash = path.find_last_of('/');
    return path.substr(slash == std::string::npos ? 0 : slash + 1);
}
bool exists(const std::string &path) { struct stat st{}; return stat(path.c_str(), &st) == 0; }
bool valid_component(const std::string &text) {
    if (text.empty() || text.size() > 255 || text == "." || text == ".." || text.front() == '-') return false;
    return text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:+-@") == std::string::npos;
}
bool valid_module(const std::string &text) {
    return valid_component(text) && text.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}
std::vector<std::string> children(const std::string &path) {
    std::vector<std::string> result;
    DIR *dir = opendir(path.c_str());
    if (!dir) return result;
    while (dirent *entry = readdir(dir)) {
        if (entry->d_name[0] != '.') result.emplace_back(entry->d_name);
    }
    closedir(dir);
    std::sort(result.begin(), result.end());
    return result;
}
const char *category_name(Category value) {
    // Literal strings are marked for gettext by the UI's translation corpus.
    static const char *names[] = {"System devices", "Processors", "Display adapters", "Network adapters",
        "Storage", "USB devices", "Input devices", "Audio",
        "Bluetooth", "Cameras", "Power and batteries", "Printers", "Other devices"};
    const auto index = static_cast<unsigned>(value);
    return index < static_cast<unsigned>(Category::Count) ? names[index] : "Other devices";
}
const char *binding_name(Binding value) {
    switch (value) {
    case Binding::Bound: return "Driver bound";
    case Binding::Unbound: return "No bound driver";
    case Binding::Interface: return "Kernel interface";
    case Binding::Unreported: return "Binding information unavailable";
    }
    return "Binding information unavailable";
}
std::string device_identity(const std::string &path) {
    std::string result;
    for (const char *key : {"vendor", "device", "subsystem_vendor", "subsystem_device", "class",
            "modalias", "idVendor", "idProduct", "serial", "name", "dev", "address"}) {
        const std::string value = read_text(path + "/" + key, 4096);
        result += std::string(key) + "=" + std::to_string(value.size()) + ":" + value + "\n";
    }
    return result;
}
namespace {
std::string event_value(const std::string &event, const std::string &key) {
    std::istringstream lines(event);
    for (std::string line; std::getline(lines, line);)
        if (line.compare(0, key.size() + 1, key + "=") == 0) return line.substr(key.size() + 1);
    return {};
}
unsigned hex_value(const std::string &text) {
    return static_cast<unsigned>(strtoul(text.c_str(), nullptr, 16));
}
Category pci_category(unsigned cls) {
    switch (cls >> 16) {
    case 1: return Category::Storage;
    case 2: return Category::Network;
    case 3: return Category::Display;
    case 4: return Category::Audio;
    case 6: case 8: case 11: return Category::System;
    case 9: return Category::Input;
    case 12: return (cls & 0xff00) == 0x0300 ? Category::USB : Category::Other;
    default: return Category::Other;
    }
}
Category usb_category(unsigned cls) {
    switch (cls) {
    case 1: return Category::Audio;
    case 2: case 10: return Category::Network;
    case 3: return Category::Input;
    case 7: return Category::Printer;
    case 8: return Category::Storage;
    case 14: return Category::Camera;
    case 224: return Category::Bluetooth;
    default: return Category::USB;
    }
}
Category class_category(const std::string &name) {
    if (name == "dmi") return Category::System;
    if (name == "net" || name == "ieee80211") return Category::Network;
    if (name == "block" || name == "nvme" || name == "scsi_host" || name == "ata_port") return Category::Storage;
    if (name == "input" || name == "hidraw") return Category::Input;
    if (name == "drm" || name == "graphics" || name == "backlight") return Category::Display;
    if (name == "sound") return Category::Audio;
    if (name == "bluetooth") return Category::Bluetooth;
    if (name == "video4linux") return Category::Camera;
    if (name == "power_supply" || name == "thermal") return Category::Power;
    if (name == "usbmisc" || name == "usb") return Category::USB;
    if (name == "printer") return Category::Printer;
    return Category::Other;
}
bool under(const std::string &path, const std::string &parent) {
    return path.size() > parent.size() && path.compare(0, parent.size() + 1, parent + "/") == 0;
}
// pci.ids and usb.ids are the distribution's hwdata files, read once per scan.
class Names {
    std::map<std::string, std::string> vendors_, products_;
public:
    Names(const char *file, const char *fallback) {
        std::ifstream stream(file);
        if (!stream) stream.open(fallback);
        std::string vendor;
        for (std::string line; std::getline(stream, line);) {
            if (line.size() >= 7 && std::isxdigit(static_cast<unsigned char>(line[0])) && line[4] == ' ') {
                vendor = line.substr(0, 4);
                const auto start = line.find_first_not_of(' ', 4);
                if (start != std::string::npos) vendors_[vendor] = line.substr(start);
            } else if (!vendor.empty() && line.size() >= 8 && line[0] == '\t' && line[1] != '\t' && line[5] == ' ') {
                const auto start = line.find_first_not_of(' ', 5);
                if (start != std::string::npos) products_[vendor + ":" + line.substr(1, 4)] = line.substr(start);
            } else if (!line.empty() && line[0] == 'C') vendor.clear();
        }
    }
    std::string lookup(const std::string &vendor, const std::string &product) const {
        char key[16];
        snprintf(key, sizeof(key), "%04x:%04x", hex_value(vendor) & 65535, hex_value(product) & 65535);
        auto item = products_.find(key);
        auto maker = vendors_.find(std::string(key, 4));
        std::string result = maker == vendors_.end() ? "" : maker->second;
        if (item != products_.end()) {
            if (!result.empty()) result += " ";
            result += item->second;
        }
        return result.empty() ? key : result;
    }
};
std::string lower(std::string text) {
    for (char &ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}
} // namespace

Inventory scan(const std::string &sys, const std::string &proc) {
    Inventory result;
    const std::string root = canonical(sys);
    if (root.empty() || !exists(root + "/devices")) {
        result.warnings.emplace_back("The sysfs device inventory is unavailable.");
        return result;
    }
    Names pci("/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids");
    Names usb("/usr/share/hwdata/usb.ids", "/usr/share/misc/usb.ids");
    std::map<std::string, size_t> paths;
    auto add = [&](const std::string &link, const std::string &bus, const std::string &cls) {
        const std::string path = canonical(link);
        if (!under(path, root + "/devices")) return;
        struct stat st{};
        if (stat(path.c_str(), &st) < 0 || !S_ISDIR(st.st_mode)) return;
        auto found = paths.find(path);
        if (found != paths.end()) {
            result.devices[found->second].properties.emplace_back("Interface", cls + "/" + leaf(link));
            return;
        }
        Device device;
        device.path = path;
        device.bus = bus;
        device.id = leaf(link);
        device.virtual_device = under(path, root + "/devices/virtual");
        const std::string event = read_text(path + "/uevent");
        device.modalias = read_text(path + "/modalias");
        if (device.modalias.empty()) device.modalias = event_value(event, "MODALIAS");
        device.driver = leaf(canonical(path + "/driver"));
        if (device.driver.empty()) device.driver = event_value(event, "DRIVER");
        device.module = leaf(canonical(path + "/driver/module"));
        device.name = read_text(path + "/product");
        if (device.name.empty()) device.name = read_text(path + "/name");
        if (device.name.empty()) device.name = read_text(path + "/device/model");
        if (bus == "pci") {
            device.category = pci_category(hex_value(read_text(path + "/class")));
            if (device.name.empty()) device.name = pci.lookup(read_text(path + "/vendor"), read_text(path + "/device"));
        } else if (bus == "usb") {
            std::string type = read_text(path + "/bInterfaceClass");
            if (type.empty()) type = read_text(path + "/bDeviceClass");
            device.category = usb_category(hex_value(type));
            if (device.name.empty() && exists(path + "/idVendor"))
                device.name = usb.lookup(read_text(path + "/idVendor"), read_text(path + "/idProduct"));
        } else if (bus == "cpu") device.category = Category::Processor;
        else if (bus == "acpi" || bus == "platform" || bus == "pnp") device.category = Category::System;
        else if (bus == "hid" || bus == "serio") device.category = Category::Input;
        else if (bus == "scsi" || bus == "nvme") device.category = Category::Storage;
        else device.category = class_category(cls);
        if (device.name.empty()) device.name = device.id;
        if (!device.driver.empty()) device.binding = Binding::Bound;
        else if (!cls.empty() || bus == "cpu") device.binding = Binding::Interface;
        else if (exists(root + "/bus/" + bus + "/drivers")) device.binding = Binding::Unbound;
        else device.binding = Binding::Unreported;
        device.identity = device_identity(path);
        if (!cls.empty()) device.properties.emplace_back("Interface", cls + "/" + device.id);
        paths[path] = result.devices.size();
        result.devices.push_back(std::move(device));
    };
    for (const auto &bus : children(root + "/bus")) {
        for (const auto &id : children(root + "/bus/" + bus + "/devices"))
            add(root + "/bus/" + bus + "/devices/" + id, bus, "");
        for (const auto &name : children(root + "/bus/" + bus + "/drivers")) {
            Driver driver;
            driver.path = root + "/bus/" + bus + "/drivers/" + name;
            driver.bus = bus;
            driver.name = name;
            driver.module = leaf(canonical(driver.path + "/module"));
            result.drivers.push_back(std::move(driver));
        }
    }
    for (const auto &cls : children(root + "/class")) {
        for (const auto &id : children(root + "/class/" + cls)) add(root + "/class/" + cls + "/" + id, cls, cls);
    }
    for (const auto &id : children(root + "/devices/system/cpu")) {
        if (id.size() > 3 && id.compare(0, 3, "cpu") == 0 && id.find_first_not_of("0123456789", 3) == std::string::npos)
            add(root + "/devices/system/cpu/" + id, "cpu", "");
    }
    std::set<std::string> loaded;
    std::istringstream lines(read_text(proc + "/modules", 4 * 1024 * 1024));
    for (std::string line, name; std::getline(lines, line);) {
        std::istringstream columns(line);
        if (columns >> name) loaded.insert(name);
    }
    std::set<std::string> modules;
    for (auto &driver : result.drivers) {
        if (!driver.module.empty()) modules.insert(driver.module);
        driver.loaded_module = loaded.count(driver.module);
        for (const auto &device : result.devices)
            if (device.bus == driver.bus && device.driver == driver.name) ++driver.devices;
    }
    for (const auto &name : children(root + "/module")) {
        if (modules.count(name)) continue;
        Driver driver;
        driver.path = root + "/module/" + name;
        driver.name = driver.module = name;
        driver.loaded_module = loaded.count(name);
        for (const auto &device : result.devices) if (device.module == name) ++driver.devices;
        result.drivers.push_back(std::move(driver));
    }
    for (const auto &bus : {"pci", "usb"})
        if (!exists(root + "/bus/" + bus + "/devices"))
            result.warnings.emplace_back(std::string("Device bus unavailable") + " /sys/bus/" + bus + "/devices");
    std::sort(result.devices.begin(), result.devices.end(), [](const Device &a, const Device &b) {
        return std::make_pair(a.category, a.name) < std::make_pair(b.category, b.name);
    });
    std::sort(result.drivers.begin(), result.drivers.end(), [](const Driver &a, const Driver &b) {
        return std::make_pair(a.name, a.bus) < std::make_pair(b.name, b.bus);
    });
    return result;
}

Properties attributes(const Device &device) {
    Properties result = device.properties;
    for (const char *key : {"vendor", "device", "subsystem_vendor", "subsystem_device", "class", "revision",
            "modalias", "uevent", "idVendor", "idProduct", "manufacturer", "product", "serial", "bcdDevice",
            "bDeviceClass", "bInterfaceClass", "bInterfaceSubClass", "bInterfaceProtocol", "authorized", "speed",
            "name", "phys", "uniq", "id/bustype", "id/vendor", "id/product", "properties", "dev", "size",
            "ro", "removable", "device/model", "device/vendor", "queue/logical_block_size", "address", "mtu",
            "operstate", "carrier", "ifindex", "type", "status", "capacity", "voltage_now", "energy_now",
            "online", "topology/core_id", "topology/physical_package_id", "power/control", "power/runtime_status"}) {
        std::string value = read_text(device.path + "/" + key);
        if (!value.empty()) result.emplace_back(key, std::move(value));
    }
    if (device.bus == "dmi") {
        for (const char *key : {"sys_vendor", "product_name", "product_version", "bios_vendor", "bios_version", "bios_date", "board_vendor", "board_name"}) {
            auto value = read_text(device.path + "/" + key);
            if (!value.empty()) result.emplace_back(key, std::move(value));
        }
    }
    return result;
}
std::string resources(const Device &device) {
    std::string result;
    for (const char *key : {"resource", "irq", "numa_node", "local_cpulist", "dma_mask_bits",
            "consistent_dma_mask_bits", "current_link_speed", "current_link_width", "max_link_speed",
            "max_link_width", "iommu_group/type"}) {
        auto value = read_text(device.path + "/" + key);
        if (!value.empty()) result += std::string(key) + "\n" + value + "\n\n";
    }
    return result;
}
std::string module_details(const std::string &name, const std::string &sys) {
    if (!valid_module(name)) return {};
    std::string result;
    for (const char *key : {"version", "srcversion", "initstate", "refcnt", "taint", "coresize", "initsize"}) {
        const auto value = read_text(sys + "/module/" + name + "/" + key);
        if (!value.empty()) result += std::string(key) + " = " + value + "\n";
    }
    for (const auto &holder : children(sys + "/module/" + name + "/holders")) result += "holder = " + holder + "\n";
    for (const auto &key : children(sys + "/module/" + name + "/parameters"))
        result += "parameter " + key + " = " + read_text(sys + "/module/" + name + "/parameters/" + key) + "\n";
    return result;
}
bool matches(const Device &device, const std::string &query) {
    return lower(device.name + " " + device.id + " " + device.bus + " " + device.driver + " " + device.module + " " + device.modalias + " " + device.path).find(lower(query)) != std::string::npos;
}
bool matches(const Driver &driver, const std::string &query) {
    return lower(driver.name + " " + driver.bus + " " + driver.module).find(lower(query)) != std::string::npos;
}
bool save_report(const std::string &path, const std::string &text, std::string &error) {
    std::string temporary = path + ".XXXXXX";
    std::vector<char> name(temporary.begin(), temporary.end());
    name.push_back(0);
    int fd = mkstemp(name.data());
    if (fd < 0) { error = strerror(errno); return false; }
    size_t offset = 0;
    while (offset < text.size()) {
        ssize_t count = write(fd, text.data() + offset, text.size() - offset);
        if (count > 0) offset += static_cast<size_t>(count);
        else if (count < 0 && errno == EINTR) continue;
        else { int saved = errno; close(fd); unlink(name.data()); error = strerror(saved); return false; }
    }
    int failure = fsync(fd) < 0 ? errno : 0;
    if (close(fd) < 0 && !failure) failure = errno;
    if (!failure && rename(name.data(), path.c_str()) < 0) failure = errno;
    if (failure) { unlink(name.data()); error = strerror(failure); return false; }
    return true;
}
} // namespace rd
