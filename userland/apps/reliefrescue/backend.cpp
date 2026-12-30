// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include "../shared/process.h"
#include <reliefos/bootloader.h>
#include <reliefos/kernel_bundle.h>
#include <gio/gio.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sstream>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>
#include <unistd.h>

#define N_(s) (s)
namespace rescue {
namespace {
constexpr const char *esp_type = "c12a7328-f81f-11d2-ba4b-00a0c93ec93b";
constexpr const char *bios_type = "21686148-6449-6e6f-744e-656564454649";
constexpr size_t log_limit = 1024 * 1024;

struct Result {
    json_object *json = json_object_new_object();
    std::string log;
    bool ok = true;
    ~Result() { json_object_put(json); }
    void add(const char *key, const std::string &value) {
        json_object_object_add(json, key, json_object_new_string_len(value.data(), static_cast<int>(value.size())));
    }
    bool fail(const char *message, int code = EINVAL) {
        ok = false;
        add("message", message);
        json_object_object_add(json, "code", json_object_new_int(code));
        append(std::string(message) + " (" + std::to_string(code) + ")\n");
        return false;
    }
    void append(const std::string &value) {
        if (log.size() < log_limit) log.append(value, 0, log_limit - log.size());
    }
};

int run(const std::vector<std::string> &arguments, Result &result, std::string *output = nullptr)
{
    std::vector<const char *> argv;
    for (const auto &argument : arguments) argv.push_back(argument.c_str());
    argv.push_back(nullptr);
    relief::Process process;
    if (!process.start(argv.data(), false)) return -process.exec_error();
    std::string captured;
    do {
        process.step();
        if (output && captured.size() < log_limit)
            captured.append(process.output(), std::min(process.output_size(), log_limit - captured.size()));
        else if (!output) result.append(process.output());
        result.append(process.errors());
        process.consume_output(process.output_size());
        process.consume_errors(process.errors_size());
        if (process.running()) g_usleep(10000);
    } while (process.running());
    if (output) *output = std::move(captured);
    return process.exec_error() ? -process.exec_error() : process.exit_code();
}

bool inventory(Result &result, std::vector<Device> &devices, std::string *raw = nullptr)
{
    std::string data;
    int status = run({"/usr/bin/lsblk", "--json", "--list", "--paths", "--bytes", "--output",
        "PATH,PKNAME,TYPE,FSTYPE,LABEL,SIZE,MOUNTPOINTS,PARTUUID,PARTTYPE,RO"}, result, &data);
    if (status || !parse_devices(data.c_str(), devices))
        return result.fail(N_("Unable to read the block device inventory."), status);
    if (raw) *raw = std::move(data);
    return true;
}

// Walk directory descriptors so offline metadata cannot redirect into the live root.
int open_member(const std::string &root, const char *relative, int flags = O_RDONLY)
{
    int directory = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory < 0) return -1;
    std::istringstream parts(relative);
    std::string member;
    while (std::getline(parts, member, '/')) {
        if (member.empty() || member == "." || member == "..") { close(directory); errno = EINVAL; return -1; }
        bool last = parts.peek() == EOF;
        int next = openat(directory, member.c_str(), (last ? flags : O_RDONLY | O_DIRECTORY) |
            O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        int error = errno;
        close(directory);
        if (next < 0) { errno = error; return -1; }
        directory = next;
    }
    return directory;
}

bool read_member(const std::string &root, const char *relative, std::string &data, size_t limit = 65536)
{
    int fd = open_member(root, relative);
    if (fd < 0) return false;
    struct stat status;
    bool valid = !fstat(fd, &status) && S_ISREG(status.st_mode) && status.st_size >= 0 &&
        static_cast<unsigned long long>(status.st_size) <= limit;
    data.clear();
    char buffer[4096];
    while (valid) {
        ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (!count) break;
        if (count < 0 || data.size() + static_cast<size_t>(count) > limit) { valid = false; break; }
        data.append(buffer, static_cast<size_t>(count));
    }
    close(fd);
    return valid;
}

bool uses_disk(const std::string &sys_path, const std::string &disk, unsigned depth = 0)
{
    char resolved[4096];
    if (depth == 16 || !realpath(sys_path.c_str(), resolved)) return false;
    std::string path(resolved);
    if (path == disk || path.compare(0, disk.size() + 1, disk + "/") == 0) return true;
    // Ventoy exposes the live ISO through a device-mapper target. Follow its
    // kernel-reported dependencies to protect the physical USB disk as well.
    std::string slaves = path + "/slaves";
    DIR *directory = opendir(slaves.c_str());
    if (!directory) return false;
    bool uses = false;
    while (auto *entry = readdir(directory)) {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") &&
            uses_disk(slaves + "/" + entry->d_name, disk, depth + 1)) {
            uses = true;
            break;
        }
    }
    closedir(directory);
    return uses;
}

bool device_idle(const Device &device, Result &result, bool writing)
{
    struct stat status;
    if (lstat(device.path.c_str(), &status))
        return result.fail(N_("The selected partition is unavailable."), errno);
    if (!S_ISBLK(status.st_mode)) return result.fail(N_("The selected partition is unavailable."), ENOTBLK);
    char disk[4096];
    if (!realpath(("/sys/class/block/" + device.parent.substr(5)).c_str(), disk))
        return result.fail(N_("The selected partition is unavailable."), errno);
    if (writing && device.readonly) return result.fail(N_("The selected device is read-only."), EROFS);
    // st_dev checks cover bind mounts and mounts in this namespace, including aliases.
    FILE *file = fopen("/proc/self/mountinfo", "re");
    if (!file) return result.fail(N_("Unable to read mounted filesystems."), errno);
    char *line = nullptr;
    size_t capacity = 0;
    bool busy = false, media = false;
    while (getline(&line, &capacity, file) >= 0) {
        unsigned maj = 0, min = 0;
        char point[4096];
        if (sscanf(line, "%*u %*u %u:%u %*s %4095s", &maj, &min, point) != 3) continue;
        if (makedev(maj, min) == status.st_rdev) busy = true;
        if (!strcmp(point, "/") || !strcmp(point, "/run/reliefosmedia")) {
            char sys[128];
            snprintf(sys, sizeof(sys), "/sys/dev/block/%u:%u", maj, min);
            media = media || uses_disk(sys, disk);
        }
    }
    bool failed = ferror(file);
    free(line);
    fclose(file);
    if (failed) return result.fail(N_("Unable to read mounted filesystems."), EIO);
    if (media) return result.fail(N_("The live system or installation medium uses this disk."), EBUSY);
    if (busy) return result.fail(N_("Unmount this partition before continuing."), EBUSY);
    file = fopen("/proc/swaps", "re");
    if (!file) return result.fail(N_("Unable to read active swap devices."), errno);
    char path[4096];
    while (fscanf(file, "%4095s%*[^\n]\n", path) == 1) {
        struct stat swap;
        if (!stat(path, &swap) && ((S_ISBLK(swap.st_mode) && swap.st_rdev == status.st_rdev) || swap.st_dev == status.st_rdev)) busy = true;
    }
    failed = ferror(file);
    fclose(file);
    if (failed) return result.fail(N_("Unable to read active swap devices."), EIO);
    return !busy || result.fail(N_("Disable swap on this partition before continuing."), EBUSY);
}

bool reliefnt_clean_ext(const std::string &path)
{
    struct utsname name;
    if (uname(&name) || strcmp(name.sysname, "ReliefNT")) return false;
    int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    unsigned char superblock[1024];
    ssize_t count;
    do { count = pread(fd, superblock, sizeof(superblock), 1024); }
    while (count < 0 && errno == EINTR);
    close(fd);
    // ext superblock magic, clean state, and the absence of the RECOVER bit.
    return count == sizeof(superblock) && superblock[0x38] == 0x53 && superblock[0x39] == 0xef &&
        superblock[0x3a] == 1 && superblock[0x3b] == 0 && !(superblock[0x60] & 4);
}

struct Mounted {
    Result &result;
    std::string directory;
    bool active = false;
    explicit Mounted(Result &value) : result(value) {}
    ~Mounted() {
        if (active && umount2(directory.c_str(), 0)) {
            result.append("\nUnmount failed: " + directory + "\n");
            result.fail(N_("Cleanup failed. The recovery mount is still active."), errno);
        } else if (!directory.empty()) rmdir(directory.c_str());
    }
    bool attach(const Device &device, bool writing) {
        if (!device_idle(device, result, writing)) return false;
        char pattern[] = "/run/reliefrescue.XXXXXX";
        char *path = mkdtemp(pattern);
        if (!path) return result.fail(N_("Unable to create a private recovery directory."), errno);
        directory = path;
        const char *options = nullptr;
        if (!writing && (device.filesystem == "ext3" || device.filesystem == "ext4")) options = "noload";
        unsigned long flags = MS_NODEV | MS_NOSUID | MS_NOEXEC;
        if (!writing) flags |= MS_RDONLY;
        if (mount(device.path.c_str(), directory.c_str(), device.filesystem.c_str(), flags, options)) {
            int error = errno;
            // ReliefNT accepts MS_RDONLY but does not parse ext's noload.
            // Fall back only for a clean superblock with no pending recovery.
            if (!options || error != EOPNOTSUPP || !reliefnt_clean_ext(device.path))
                return result.fail(N_("Unable to mount the selected partition."), error);
            if (mount(device.path.c_str(), directory.c_str(), device.filesystem.c_str(), flags, nullptr))
                return result.fail(N_("Unable to mount the selected partition."), errno);
        }
        active = true;
        return true;
    }
    bool detach() {
        if (active && umount2(directory.c_str(), 0))
            return result.fail(N_("Cleanup failed. The recovery mount is still active."), errno);
        active = false;
        if (!directory.empty()) rmdir(directory.c_str());
        directory.clear();
        return true;
    }
};

bool system_details(const std::string &root, Result &result, std::string &release, std::vector<std::string> &accounts)
{
    std::string os, passwd;
    if (!read_member(root, "usr/lib/reliefos/os-release", os) ||
        ("\n" + os).find("\nID=reliefos\n") == std::string::npos)
        return result.fail(N_("Select an installed ReliefOS root partition."), ENOENT);
    if (read_member(root, "usr/lib/reliefos/kernel/current-release", release, 32) &&
        !release.empty() && release.back() == '\n') {
        release.pop_back();
        if (!safe_scalar(release, 31)) release.clear();
    } else release.clear();
    if (!read_member(root, "etc/passwd", passwd) || !parse_accounts(passwd, accounts))
        return result.fail(N_("Unable to read installed login accounts."));
    result.add("release", release);
    json_object *users = json_object_new_array();
    for (const auto &name : accounts) json_object_array_add(users, json_object_new_string(name.c_str()));
    json_object_object_add(result.json, "accounts", users);
    result.append(release.empty() ? "ReliefOS\n" : "ReliefOS\nKernel: " + release + "\n");
    return true;
}

bool check_filesystem(const Device &device, bool repair, Result &result)
{
    if (!ext_filesystem(device.filesystem) && device.filesystem != "vfat")
        return result.fail(N_("This filesystem has no supported recovery checker."), ENOTSUP);
    if (!device_idle(device, result, repair)) return false;
    int held = -1;
    std::vector<std::string> arguments;
    if (ext_filesystem(device.filesystem))
        arguments = {"/usr/bin/e2fsck", repair ? "-p" : "-n", "-f", device.path};
    else {
        // e2fsck acquires its own exclusive claim for repairs. dosfstools
        // does not, so hold it here through both the repair and verification.
        held = open(device.path.c_str(), O_RDONLY | O_EXCL | O_NOFOLLOW | O_CLOEXEC);
        if (held < 0) return result.fail(N_("Unable to claim the unmounted partition."), errno);
        arguments = {"/usr/bin/fsck.fat", repair ? "-a" : "-n", device.path};
    }
    int status = run(arguments, result);
    bool success = fsck_success(device.filesystem, repair, status);
    if (repair && device.filesystem == "vfat" && success) {
        result.append("\nVerifying repaired FAT filesystem\n");
        status = run({"/usr/bin/fsck.fat", "-n", device.path}, result);
        success = fsck_success(device.filesystem, false, status);
    }
    if (held >= 0) close(held);
    json_object_object_add(result.json, "checker_status", json_object_new_int(status));
    if (!success) return result.fail(N_("The filesystem checker reported remaining errors."), status);
    if (ext_filesystem(device.filesystem) && (status & 2)) result.add("message", N_("Filesystem corrected. Reboot before using this partition."));
    else result.add("message", repair ? N_("Filesystem repair completed.") : N_("Filesystem check completed."));
    return true;
}

bool safe_account_paths(const std::string &root)
{
    int fd = open_member(root, "etc", O_RDONLY | O_DIRECTORY);
    if (fd < 0) return false;
    DIR *directory = fdopendir(fd);
    if (!directory) { close(fd); return false; }
    auto regular = [fd](const char *name) {
        struct stat status;
        return !fstatat(fd, name, &status, AT_SYMLINK_NOFOLLOW) &&
            S_ISREG(status.st_mode) && status.st_nlink == 1;
    };
    bool valid = regular("passwd") && regular("shadow");
    // Shadow can open PID-named lock staging files, configuration and
    // backup paths. Inspect existing entries before passing it the prefix.
    while (valid) {
        errno = 0;
        const auto *entry = readdir(directory);
        if (!entry) { valid = !errno; break; }
        const char *name = entry->d_name;
        if (!strcmp(name, "login.defs") || !strcmp(name, "passwd-") || !strcmp(name, "shadow-") ||
            !strncmp(name, "passwd.", 7) || !strncmp(name, "shadow.", 7))
            valid = regular(name);
    }
    closedir(directory);
    return valid;
}

bool reset_password(const std::string &root, const std::string &user,
    const std::vector<std::string> &accounts, Result &result)
{
    if (std::find(accounts.begin(), accounts.end(), user) == accounts.end())
        return result.fail(N_("Select an installed login account."));
    if (!safe_account_paths(root))
        return result.fail(N_("The installed account database is unsafe or incomplete."));
    // Shadow's --prefix uses host tools and locking without executing target code.
    std::string password;
    for (size_t i = 0; i <= 512; ++i) {
        int ch = getchar();
        if (ch == EOF || ch == '\n') break;
        password.push_back(static_cast<char>(ch));
    }
    if (!valid_password(password)) {
        explicit_bzero(password.data(), password.size());
        return result.fail(N_("Use a nonempty password of at most 512 bytes without colon or line breaks."));
    }
    std::string input = user + ":" + password + "\n";
    explicit_bzero(password.data(), password.size());
    GError *error = nullptr;
    GSubprocess *child = g_subprocess_new(static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE), &error,
        "/usr/bin/chpasswd", "--prefix", root.c_str(), nullptr);
    bool success = false;
    if (child) {
        // Neither the supplied password nor tool output enters the operation log.
        success = g_subprocess_communicate_utf8(child, input.c_str(), nullptr, nullptr, nullptr, &error) &&
            g_subprocess_get_successful(child);
        g_object_unref(child);
    }
    explicit_bzero(input.data(), input.size());
    g_clear_error(&error);
    if (!success) return result.fail(N_("Password reset failed."), EIO);
    for (const char *name : {"etc/shadow", "etc/passwd"}) {
        int fd = open_member(root, name);
        int status = fd < 0 ? -1 : fsync(fd);
        if (fd >= 0) close(fd);
        if (status) return result.fail(N_("Unable to synchronize the account database."), errno);
    }
    int directory = open_member(root, "etc", O_RDONLY | O_DIRECTORY);
    int synced = directory < 0 ? -1 : fsync(directory);
    if (directory >= 0) close(directory);
    if (synced) return result.fail(N_("Unable to synchronize the account database."), errno);
    result.add("message", N_("Password updated."));
    return true;
}

bool bundle_digest(const std::string &name)
{
    return name.size() == 64 && name.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::string installed_bundle(const std::string &root, const std::string &release, const char *boot)
{
    // Installer and kernel updates retain the checked, machine-specific bundle
    // under .reliefos. The pacman module directory alone has no initramfs.
    std::string modules = "usr/lib/modules/" + release + "/";
    std::string kernel, abi;
    if (!read_member(root, (modules + "rntImage").c_str(), kernel, 128 * 1024 * 1024) ||
        !read_member(root, (modules + "module.abi").c_str(), abi, 65) || abi.size() != 65 || abi.back() != '\n')
        return {};
    abi.pop_back();
    gchar *hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256,
        reinterpret_cast<const guchar *>(kernel.data()), kernel.size());
    std::string kernel_hash = hash ? hash : "";
    g_free(hash);
    std::string relative = ".reliefos/kernel-bundles/" + release;
    std::string directory = root + "/" + relative;
    auto matches = [&](const std::string &digest) {
        if (!bundle_digest(digest)) return false;
        reliefos_kernel_slot identity{};
        return !reliefos_kernel_bundle_describe((directory + "/" + digest).c_str(), release.c_str(), &identity) &&
            digest == identity.initramfs_sha256 && kernel_hash == identity.kernel_sha256 && abi == identity.module_abi;
    };
    reliefos_kernel_boot_status status{};
    if (!reliefos_kernel_bundle_boot_status(boot, &status)) {
        for (const auto *slot : {&status.latest, &status.confirmed})
            if (release == slot->release && matches(slot->initramfs_sha256))
                return directory + "/" + slot->initramfs_sha256;
    }
    int fd = open_member(root, relative.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd < 0) return {};
    DIR *entries = fdopendir(fd);
    if (!entries) { close(fd); return {}; }
    std::string best;
    struct timespec newest{};
    std::vector<std::pair<std::string, struct timespec>> candidates;
    while (auto *entry = readdir(entries)) {
        struct stat candidate;
        if (bundle_digest(entry->d_name) &&
            !fstatat(fd, entry->d_name, &candidate, AT_SYMLINK_NOFOLLOW) && S_ISDIR(candidate.st_mode))
            candidates.emplace_back(entry->d_name, candidate.st_mtim);
    }
    closedir(entries);
    for (const auto &candidate : candidates) {
        const auto &time = candidate.second;
        bool preferred = best.empty() || time.tv_sec > newest.tv_sec || (time.tv_sec == newest.tv_sec &&
            (time.tv_nsec > newest.tv_nsec || (time.tv_nsec == newest.tv_nsec && candidate.first < best)));
        if (preferred && matches(candidate.first)) {
            best = candidate.first;
            newest = time;
        }
    }
    return best.empty() ? std::string{} : directory + "/" + best;
}

bool repair_boot(const Device &device, const Device &esp, const std::string &root,
    const std::string &release, const std::string &modes, Result &result)
{
    if (release.empty()) return result.fail(N_("The installed kernel release record is invalid."));
    if (esp.filesystem != "vfat" || esp.type != esp_type || esp.parent != device.parent || !safe_scalar(device.uuid, 36))
        return result.fail(N_("Choose an EFI system partition on the same disk as the installed root."));
    if (modes != "uefi" && modes != "bios" && modes != "both") return result.fail(N_("Select a boot mode."));
    Mounted boot(result);
    if (!boot.attach(esp, true)) return false;
    char instance[1024];
    int status = reliefos_boot_prepare_instance(boot.directory.c_str(), device.uuid.c_str(), instance, sizeof(instance));
    reliefos_boot_install_options options = {};
    options.source = "/install/esp";
    options.boot_dir = instance;
    options.disk_path = device.parent.c_str();
    options.root_partuuid = device.uuid.c_str();
    options.install_bios = modes != "uefi";
    options.install_uefi = modes != "bios";
    options.preserve_rollback = 1;
    if (!status) {
        std::string bundle = installed_bundle(root, release, instance);
        if (bundle.empty()) return result.fail(N_("No verified boot bundle matches the installed kernel."), ENOENT);
        status = reliefos_boot_repair_instance_release(&options, bundle.c_str(), boot.directory.c_str(), release.c_str());
    }
    if (status) return result.fail(N_("Bootloader repair failed. See the operation details."), status);
    if (options.install_uefi) result.append("EFI loader: /EFI/ReliefOS/" + device.uuid + "/grubx64.efi\n");
    result.add("message", N_("Bootloader repaired using the installed kernel bundle."));
    return true;
}

void report(const Device *device, Result &result)
{
    result.append("ReliefRescue diagnostic report\n\n");
    for (const auto &command : std::vector<std::vector<std::string>>{
        {"/usr/bin/uname", "-a"},
        {"/usr/bin/lsblk", "--paths", "--bytes", "--output", "NAME,SIZE,TYPE,FSTYPE,LABEL,MODEL,TRAN,MOUNTPOINTS"},
        {"/usr/bin/journalctl", "--kernel", "--boot", "--no-pager", "--lines=250", "--output=short-monotonic"}}) {
        result.append("\n$ " + command[0] + "\n");
        int status = run(command, result);
        result.append("\nExit status: " + std::to_string(status) + "\n");
    }
    if (device) {
        Mounted root(result);
        if (!root.attach(*device, false)) return;
        std::string release;
        std::vector<std::string> accounts;
        if (!system_details(root.directory, result, release, accounts)) return;
        std::string journal = root.directory + "/var/log/journal";
        int fd = open_member(root.directory, "var/log/journal", O_RDONLY | O_DIRECTORY);
        if (fd >= 0) {
            close(fd);
            result.append("\nInstalled-system kernel journal\n");
            int status = run({"/usr/bin/journalctl", "--directory=" + journal, "--kernel",
                "--no-pager", "--lines=250", "--output=short-monotonic"}, result);
            result.append("\nExit status: " + std::to_string(status) + "\n");
        }
    }
    result.add("message", N_("Diagnostic report collected. Save it to keep a copy."));
}
}

int worker(int argc, char **argv)
{
    Result result;
    int lock = -1;
    auto operation = [&]() {
        if (geteuid()) return result.fail(N_("Administrator authorization is required."), EPERM);
        struct stat live;
        if (lstat("/etc/reliefos/live-image", &live) || !S_ISREG(live.st_mode))
            return result.fail(N_("Start ReliefRescue from the installer environment."), EPERM);
        if (argc < 3) return result.fail(N_("Invalid recovery request."));
        const std::string action = argv[2];
        bool known = action == "scan" || action == "inspect" || action == "check" || action == "repair" ||
            action == "password" || action == "boot" || action == "report";
        int expected = action == "boot" ? 6 : action == "password" ? 5 : action == "scan" ? 3 : 4;
        if (!known || (argc != expected && !(action == "report" && argc == 3)))
            return result.fail(N_("Invalid recovery request."));
        lock = open("/run/reliefrescue.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
        struct stat lock_status;
        if (lock < 0 || fstat(lock, &lock_status) || !S_ISREG(lock_status.st_mode) || lock_status.st_uid ||
            flock(lock, LOCK_EX | LOCK_NB)) return result.fail(N_("Another recovery operation is running."), EBUSY);
        std::vector<Device> devices;
        std::string raw;
        if (!inventory(result, devices, &raw)) return false;
        if (action == "scan") {
            json_object_object_add(result.json, "inventory", json_tokener_parse(raw.c_str()));
            result.add("message", N_("Choose the installed system or a filesystem to recover."));
            return true;
        }
        const Device *selected = nullptr;
        if (argc >= 4) for (const auto &device : devices) if (device.path == argv[3]) selected = &device;
        if (action == "report") {
            if (argc == 4 && !selected) return result.fail(N_("The selected partition is unavailable."), ENODEV);
            report(selected, result);
            return result.ok;
        }
        if (!selected) return result.fail(N_("The selected partition is unavailable."), ENODEV);
        if (action == "check" || action == "repair") return check_filesystem(*selected, action == "repair", result);
        if (!ext_filesystem(selected->filesystem)) return result.fail(N_("Select an installed ReliefOS root partition."));
        Mounted root(result);
        if (!root.attach(*selected, false)) return false;
        std::string release;
        std::vector<std::string> accounts;
        if (!system_details(root.directory, result, release, accounts)) return false;
        if (action == "password") {
            if (!root.detach() || !root.attach(*selected, true) ||
                !system_details(root.directory, result, release, accounts)) return false;
            return reset_password(root.directory, argv[4], accounts, result);
        }
        if (action == "boot") {
            const Device *esp = nullptr;
            for (const auto &device : devices) if (device.path == argv[4]) esp = &device;
            if (!esp) return result.fail(N_("Choose an EFI system partition on the same disk as the installed root."));
            return repair_boot(*selected, *esp, root.directory, release, argv[5], result);
        }
        json_object_object_add(result.json, "bios_available", json_object_new_boolean(std::any_of(devices.begin(), devices.end(),
            [&](const Device &device) { return device.parent == selected->parent && device.type == bios_type; })));
        result.add("message", N_("Installed system inspected. Select a recovery operation."));
        return true;
    };
    operation();
    if (lock >= 0) close(lock);
    result.add("log", result.log);
    json_object_object_add(result.json, "ok", json_object_new_boolean(result.ok));
    puts(json_object_to_json_string_ext(result.json, JSON_C_TO_STRING_PLAIN));
    return result.ok ? 0 : 1;
}
}
