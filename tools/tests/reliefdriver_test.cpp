// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
static void file(const fs::path &path, const std::string &contents) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path);
    stream << contents;
    assert(stream.good());
}
static const rd::Device &find(const rd::Inventory &inventory, const char *id) {
    auto item = std::find_if(inventory.devices.begin(), inventory.devices.end(),
        [id](const rd::Device &device) { return device.id == id; });
    assert(item != inventory.devices.end());
    return *item;
}
int main(int argc, char **argv) {
    assert(argc == 2);
    const fs::path work(argv[1]), sys = work / "sys", proc = work / "proc";
    const fs::path pci = sys / "devices/pci0000:00/0000:00:02.0";
    const fs::path unbound = sys / "devices/pci0000:00/0000:00:03.0";
    const fs::path absent = sys / "devices/legacy0";
    const fs::path usb = sys / "devices/usb1/1-2";
    const fs::path input = sys / "devices/virtual/input/input0";
    const fs::path driver = sys / "bus/pci/drivers/test_net";
    file(pci / "vendor", "0x8086\n");
    file(pci / "device", "0x1234\n");
    file(pci / "class", "0x020000\n");
    file(pci / "modalias", "pci:v00008086d00001234\n");
    file(pci / "irq", "18\n");
    file(pci / "resource", "0x1000 0x2000 0x200\n");
    file(unbound / "class", "0x010802\n");
    file(absent / "name", "Legacy device\n");
    file(usb / "product", "USB Test Mouse\n");
    file(usb / "bDeviceClass", "03\n");
    file(input / "name", "Input device\n");
    file(sys / "devices/system/cpu/cpu0/online", "1\n");
    file(sys / "module/test_net/version", "1.2\n");
    file(sys / "module/test_net/refcnt", "1\n");
    file(sys / "module/test_net/parameters/mode", "auto\n");
    file(sys / "module/builtin_param/parameters/enabled", "Y\n");
    file(proc / "modules", "test_net 100 1 - Live 0x0\n");
    fs::create_directories(driver);
    fs::create_directory_symlink(sys / "module/test_net", driver / "module");
    fs::create_directory_symlink(driver, pci / "driver");
    for (const auto &entry : {std::make_pair("pci", pci), std::make_pair("pci", unbound),
            std::make_pair("legacy", absent), std::make_pair("usb", usb)}) {
        fs::create_directories(sys / "bus" / entry.first / "devices");
        fs::create_directory_symlink(entry.second, sys / "bus" / entry.first / "devices" / entry.second.filename());
    }
    fs::create_directories(sys / "class/input");
    fs::create_directory_symlink(input, sys / "class/input/input0");
    fs::create_directories(sys / "class/net");
    fs::create_directory_symlink(pci, sys / "class/net/alias0");
    fs::create_directory_symlink("/etc", sys / "class/net/escape");
    fs::create_directory_symlink(sys / "devices/missing", sys / "class/net/disappeared");
    const auto inventory = rd::scan(sys, proc);
    assert(inventory.devices.size() == 6);
    const auto &network = find(inventory, "0000:00:02.0");
    assert(network.category == rd::Category::Network);
    assert(network.binding == rd::Binding::Bound);
    assert(network.driver == "test_net" && network.module == "test_net");
    assert(!network.properties.empty()); // Class aliases are deduplicated.
    assert(find(inventory, "0000:00:03.0").binding == rd::Binding::Unbound);
    assert(find(inventory, "legacy0").binding == rd::Binding::Unreported);
    assert(find(inventory, "input0").binding == rd::Binding::Interface);
    assert(find(inventory, "input0").virtual_device);
    assert(find(inventory, "cpu0").category == rd::Category::Processor);
    assert(find(inventory, "1-2").category == rd::Category::Input);
    assert(rd::resources(network).find("0x1000") != std::string::npos);
    assert(rd::module_details("test_net", sys).find("mode = auto") != std::string::npos);
    assert(rd::matches(network, "TEST_NET") && rd::matches(network, "8086"));
    auto registered = std::find_if(inventory.drivers.begin(), inventory.drivers.end(),
        [](const rd::Driver &entry) { return entry.bus == "pci" && entry.name == "test_net"; });
    assert(registered != inventory.drivers.end() && registered->devices == 1 && registered->loaded_module);
    assert(inventory.drivers.size() == 2);
    assert(!inventory.warnings.size());
    const std::string identity = rd::device_identity(pci);
    file(pci / "device", "0xabcd\n");
    assert(identity != rd::device_identity(pci));
    assert(rd::valid_component("0000:00:02.0") && rd::valid_component("1-2:1.0"));
    for (const char *bad : {"", ".", "..", "../../pci", "-r", "x\ny", "a b", "$(id)", "a/b"})
        assert(!rd::valid_component(bad));
    assert(rd::valid_module("iwlwifi_9000"));
    for (const char *bad : {"--force", "../driver.ko", "a.ko", "a:b"}) assert(!rd::valid_module(bad));
    std::string error;
    const auto path = work / "report.txt";
    assert(rd::save_report(path, "Hardware report\n中文 日本語\n", error));
    assert(rd::read_text(path).find("日本語") != std::string::npos);
    struct stat st{};
    assert(stat(path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    assert(rd::save_report(path, "Replacement", error));
    assert(rd::read_text(path) == "Replacement");
    assert(!rd::save_report(work / "missing/report.txt", "x", error) && !error.empty());
    assert(rd::scan(work / "missing", proc).warnings.size() == 1);
    fs::remove_all(sys / "bus/usb");
    assert(rd::scan(sys, proc).warnings.size() == 1);
    assert(rd::scan(sys, proc).devices.size() == 5);
    // Simulate unplugging a function between scans.
    fs::remove_all(pci);
    assert(rd::scan(sys, proc).devices.size() == 4);
    puts("PASS ReliefDriver classification, binding states, aliases, hotplug, modules, input validation and reports");
}
