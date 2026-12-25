// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace rd {
namespace {
int failure(const char *message) { fprintf(stderr, "%s\n", message); return 1; }
bool sysfs_directory(int fd) {
    struct statfs fs{};
    return fstatfs(fd, &fs) == 0 && static_cast<unsigned long>(fs.f_type) == 0x62656572UL;
}
int store(int directory, const std::string &attribute, const std::string &value) {
    int fd = openat(directory, attribute.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) { perror(attribute.c_str()); return 1; }
    const std::string payload = value + "\n";
    // A sysfs store is one whole write. A short write must never be retried as
    // a second operation against a potentially changed device.
    ssize_t count;
    do { count = write(fd, payload.data(), payload.size()); } while (count < 0 && errno == EINTR);
    int error = count < 0 ? errno : count != static_cast<ssize_t>(payload.size()) ? EIO : 0;
    if (close(fd) < 0 && !error) error = errno;
    if (error) { fprintf(stderr, "%s: %s\n", attribute.c_str(), strerror(error)); return 1; }
    puts("Operation completed.");
    return 0;
}
int device_action(const std::string &action, char **argv) {
    const std::string bus = argv[3], id = argv[4], expected_path = argv[5];
    const std::string identity = argv[6], driver = argv[7];
    if (!valid_component(bus) || !valid_component(id) ||
        (!driver.empty() && !valid_component(driver)) || identity.size() > 65536)
        return failure("Invalid device identifier.");
    const std::string alias = "/sys/bus/" + bus + "/devices/" + id;
    const std::string path = canonical(alias);
    if (path.empty() || path.compare(0, 13, "/sys/devices/") != 0 || path != expected_path ||
        device_identity(path) != identity)
        return failure("The device changed or was removed. Refresh the inventory.");
    int directory = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory < 0) { perror("device"); return 1; }
    if (!sysfs_directory(directory)) { close(directory); return failure("The device is outside sysfs."); }
    const std::string current_driver = leaf(canonical(path + "/driver"));
    std::string control, value;
    int target = directory;
    if (action == "probe") {
        if (!current_driver.empty()) { close(directory); return failure("A driver is already bound."); }
        target = open(("/sys/bus/" + bus).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        control = "drivers_probe";
        value = id;
    } else if (action == "unbind" || action == "bind") {
        if (driver.empty() || (action == "unbind" && current_driver != driver) ||
            (action == "bind" && !current_driver.empty())) {
            close(directory);
            return failure("The driver binding changed. Refresh the inventory.");
        }
        target = open(("/sys/bus/" + bus + "/drivers/" + driver).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        control = action;
        value = id;
    } else {
        // Runtime power policy uses the Linux power/control ABI.
        control = "power/control";
        value = action == "power-auto" ? "auto" : "on";
    }
    int result = 1;
    if (target < 0) perror("driver control");
    else if (!sysfs_directory(target)) failure("The control is outside sysfs.");
    else if (canonical(alias) != path || device_identity(path) != identity)
        failure("The device changed before the operation. Refresh the inventory.");
    else result = store(target, control, value);
    if (target >= 0 && target != directory) close(target);
    close(directory);
    return result;
}
} // namespace
int admin_main(int argc, char **argv) {
    if (argc < 3) return failure("Invalid administrator request.");
    const std::string action = argv[2];
    const bool device = action == "probe" || action == "bind" || action == "unbind" ||
        action == "power-auto" || action == "power-on";
    const bool module = action == "load" || action == "unload";
    if ((device && argc != 8) || (module && (argc != 4 || !valid_module(argv[3]))) ||
        ((action == "logs" || action == "rescan-pci") && argc != 3) ||
        (!device && !module && action != "logs" && action != "rescan-pci"))
        return failure("Invalid administrator request.");
    if (geteuid() != 0) return failure("Administrator privileges are required. Use sudo.");
    // Serialize ReliefDriver operations across windows and users. The kernel
    // continues to own hotplug, device lifetime and module reference checks.
    int lock = open("/run/reliefdriver.lock", O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    struct stat st{};
    if (lock < 0 || fstat(lock, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != 0 ||
        flock(lock, LOCK_EX | LOCK_NB) < 0) {
        if (lock >= 0) close(lock);
        return failure("Another driver operation is active or the operation lock is unavailable.");
    }
    if (device) { int result = device_action(action, argv); close(lock); return result; }
    if (module) {
        // Keep the lock across exec. kmod owns dependency resolution and
        // refuses removal of modules still used by devices or other modules.
        fcntl(lock, F_SETFD, 0);
        if (action == "load") execl("/usr/bin/modprobe", "modprobe", "--use-blacklist", "--", argv[3], static_cast<char *>(nullptr));
        else execl("/usr/bin/rmmod", "rmmod", "--", argv[3], static_cast<char *>(nullptr));
        perror("kmod");
        close(lock);
        return 1;
    }
    if (action == "logs") {
        close(lock);
        execl("/usr/bin/journalctl", "journalctl", "--dmesg", "--boot=0", "--no-pager",
            "--lines=400", "--output=short-monotonic", static_cast<char *>(nullptr));
        perror("journalctl");
        return 1;
    }
    int directory = open("/sys/bus/pci", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    int result = 1;
    if (directory >= 0 && sysfs_directory(directory)) result = store(directory, "rescan", "1");
    else failure("PCI rescan is unavailable.");
    if (directory >= 0) close(directory);
    close(lock);
    return result;
}
} // namespace rd
