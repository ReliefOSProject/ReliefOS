// SPDX-License-Identifier: Apache-2.0
#ifndef RELIEFDRIVER_MODEL_H
#define RELIEFDRIVER_MODEL_H
#include <string>
#include <utility>
#include <vector>

namespace rd {
enum class Category {
    System, Processor, Display, Network, Storage, USB, Input, Audio,
    Bluetooth, Camera, Power, Printer, Other, Count
};
enum class Binding { Bound, Unbound, Interface, Unreported };
using Properties = std::vector<std::pair<std::string, std::string>>;
struct Device {
    std::string path, bus, id, name, driver, module, modalias, identity;
    Category category = Category::Other;
    Binding binding = Binding::Unreported;
    bool virtual_device = false;
    Properties properties;
};
struct Driver {
    std::string path, bus, name, module;
    bool loaded_module = false;
    unsigned devices = 0;
};
struct Inventory {
    std::vector<Device> devices;
    std::vector<Driver> drivers;
    std::vector<std::string> warnings;
};
const char *category_name(Category);
const char *binding_name(Binding);
std::string read_text(const std::string &, size_t limit = 65536);
std::string canonical(const std::string &);
std::string leaf(const std::string &);
std::vector<std::string> children(const std::string &);
bool exists(const std::string &);
bool valid_component(const std::string &);
bool valid_module(const std::string &);
std::string device_identity(const std::string &);
Inventory scan(const std::string &sys = "/sys", const std::string &proc = "/proc");
Properties attributes(const Device &);
std::string resources(const Device &);
std::string module_details(const std::string &, const std::string &sys = "/sys");
bool matches(const Device &, const std::string &);
bool matches(const Driver &, const std::string &);
bool save_report(const std::string &path, const std::string &text, std::string &error);
int admin_main(int, char **);
} // namespace rd
#endif
