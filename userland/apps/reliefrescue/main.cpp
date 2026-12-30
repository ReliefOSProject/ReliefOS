// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include "../fltk_support.h"
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Output.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Display.H>
#include <gio/gio.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
class Rescue {
    Fl_Double_Window window{860, 680, "ReliefRescue"};
    Fl_Group controls{0, 0, 860, 440};
    Fl_Choice target{155, 20, 540, 30, T("Root partition")};
    Fl_Button refresh{710, 20, 130, 30, T("Refresh")};
    Fl_Output system{155, 65, 540, 30, T("Installed system")};
    Fl_Button inspect{710, 65, 130, 30, T("Inspect")};
    Fl_Tabs tabs{20, 120, 820, 300};
    Fl_Group boot_tab{20, 150, 820, 270, T("Bootloader")};
    Fl_Box boot_help{45, 170, 765, 55, T("Restore GRUB with the installed kernel and initramfs. Select the EFI system partition and firmware mode.")};
    Fl_Choice esp{245, 245, 550, 30, T("EFI system partition")};
    Fl_Choice mode{245, 290, 340, 30, T("Firmware mode")};
    Fl_Button boot{590, 355, 205, 36, T("Repair bootloader")};
    Fl_Group *filesystem_tab = nullptr;
    Fl_Choice *filesystem = nullptr;
    Fl_Button *check = nullptr, *repair = nullptr;
    Fl_Group *password_tab = nullptr;
    Fl_Choice *account = nullptr;
    Fl_Secret_Input *password = nullptr, *confirmation = nullptr;
    Fl_Button *reset = nullptr;
    Fl_Group *report_tab = nullptr;
    Fl_Button *collect = nullptr;
    Fl_Box *report_help = nullptr;
    Fl_Progress *progress = nullptr;
    Fl_Text_Display *details = nullptr;
    Fl_Text_Buffer buffer;
    Fl_Box *status = nullptr;
    Fl_Button *save = nullptr, *close = nullptr;
    GSubprocess *process = nullptr;
    std::vector<rescue::Device> devices;
    std::vector<size_t> targets, filesystems, esps;
    std::string action, selected, report_text;
    bool inspected = false;
    double pulse = 0;

    void set_status(const char *message) {
        status->copy_label(message);
        status->redraw();
    }
    static int add_choice(Fl_Choice &choice, const std::string &label) {
        // FLTK menu delimiters in disk labels must remain literal text.
        choice.add(" ");
        int index = choice.size() - 2;
        choice.replace(index, label.c_str());
        return index;
    }
    const rescue::Device *root_device() {
        int value = target.value();
        return value < 0 || static_cast<size_t>(value) >= targets.size() ? nullptr : &devices[targets[value]];
    }
    const rescue::Device *filesystem_device() {
        int value = filesystem->value();
        return value < 0 || static_cast<size_t>(value) >= filesystems.size() ? nullptr : &devices[filesystems[value]];
    }
    void update_target() {
        inspected = false;
        system.value("");
        account->clear();
        password->value("");
        confirmation->value("");
        esp.clear();
        esps.clear();
        boot.deactivate();
        reset->deactivate();
        const auto *root = root_device();
        if (root) for (size_t i = 0; i < devices.size(); ++i) {
            if (devices[i].filesystem == "vfat" && devices[i].parent == root->parent &&
                devices[i].type == "c12a7328-f81f-11d2-ba4b-00a0c93ec93b") {
                add_choice(esp, devices[i].path + "  " + devices[i].label);
                esps.push_back(i);
            }
        }
        if (!esps.empty()) esp.value(0);
        inspect.activate();
        if (!root) inspect.deactivate();
    }
    void fill_inventory(json_object *object) {
        json_object *inventory = nullptr;
        if (!json_object_object_get_ex(object, "inventory", &inventory) ||
            !rescue::parse_devices(json_object_to_json_string(inventory), devices)) {
            set_status(T("Unable to read the block device inventory."));
            return;
        }
        target.clear();
        filesystem->clear();
        targets.clear();
        filesystems.clear();
        for (size_t i = 0; i < devices.size(); ++i) {
            const auto &device = devices[i];
            char size[48];
            snprintf(size, sizeof(size), "  %.1f GiB", device.size / (1024.0 * 1024 * 1024));
            std::string label = device.path + "  " + device.filesystem + size + "  " + device.label;
            if (device.mounted) label += std::string("  (") + T("mounted") + ")";
            if (device.readonly) label += std::string("  (") + T("read-only") + ")";
            if (rescue::ext_filesystem(device.filesystem)) {
                add_choice(target, label);
                targets.push_back(i);
            }
            if (rescue::ext_filesystem(device.filesystem) || device.filesystem == "vfat") {
                add_choice(*filesystem, label);
                filesystems.push_back(i);
            }
        }
        if (!targets.empty()) target.value(0);
        if (!filesystems.empty()) filesystem->value(0);
        update_target();
    }
    void finish(GAsyncResult *response) {
        gchar *output = nullptr, *errors = nullptr;
        GError *error = nullptr;
        bool communicated = g_subprocess_communicate_utf8_finish(process, response, &output, &errors, &error);
        json_object *object = output ? json_tokener_parse(output) : nullptr;
        controls.activate();
        save->activate();
        close->activate();
        progress->hide();
        json_object *ok = nullptr;
        bool success = communicated && object && g_subprocess_get_successful(process) &&
            json_object_object_get_ex(object, "ok", &ok) && json_object_get_boolean(ok);
        if (object) {
            set_status(gettext(rescue::text(object, "message")));
            std::string log = rescue::text(object, "log");
            if (errors && action != "password") log += errors;
            json_object *code = nullptr;
            if (json_object_object_get_ex(object, "code", &code))
                log += "\n" + std::string(T("Error code")) + " " + std::to_string(json_object_get_int(code)) + "\n";
            buffer.text(log.c_str());
            if (success && action == "scan") fill_inventory(object);
            if (success && action == "inspect") {
                inspected = true;
                selected = root_device() ? root_device()->path : "";
                std::string release = rescue::text(object, "release");
                system.value(release.empty() ? "ReliefOS" : ("ReliefOS / ReliefNT " + release).c_str());
                account->clear();
                json_object *users = nullptr;
                if (json_object_object_get_ex(object, "accounts", &users) && json_object_is_type(users, json_type_array)) {
                    for (size_t i = 0; i < json_object_array_length(users); ++i)
                        add_choice(*account, json_object_get_string(json_object_array_get_idx(users, i)));
                }
                if (account->size() > 1) account->value(0);
                json_object *bios = nullptr;
                mode.value(json_object_object_get_ex(object, "bios_available", &bios) && json_object_get_boolean(bios) ? 2 : 0);
            }
            if (success && action == "report") report_text = log;
        } else {
            set_status(T("Recovery helper failed or authorization was cancelled."));
            buffer.text(error ? error->message : errors ? errors : "");
        }
        if (inspected) { boot.activate(); reset->activate(); }
        else { boot.deactivate(); reset->deactivate(); }
        if (esps.empty()) boot.deactivate();
        if (account->size() <= 1) reset->deactivate();
        g_clear_error(&error);
        g_free(output);
        g_free(errors);
        json_object_put(object);
        g_clear_object(&process);
        window.redraw();
    }
    void start(const std::string &operation, std::vector<std::string> arguments, const char *input = "") {
        if (process) return;
        std::vector<const char *> argv;
        if (geteuid()) { argv.push_back("/usr/bin/pkexec"); argv.push_back("--disable-internal-agent"); }
        argv.push_back("/usr/bin/reliefrescue");
        argv.push_back("--worker");
        argv.push_back(operation.c_str());
        for (const auto &argument : arguments) argv.push_back(argument.c_str());
        argv.push_back(nullptr);
        GError *error = nullptr;
        process = g_subprocess_newv(argv.data(), static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
            G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE), &error);
        if (!process) {
            set_status(T("Unable to start the recovery helper."));
            buffer.text(error ? error->message : "");
            g_clear_error(&error);
            return;
        }
        action = operation;
        controls.deactivate();
        save->deactivate();
        close->deactivate();
        buffer.text("");
        set_status(T("Recovery operation in progress. Keep the device connected."));
        progress->show();
        g_subprocess_communicate_utf8_async(process, input, nullptr,
            [](GObject *, GAsyncResult *response, gpointer data) { static_cast<Rescue *>(data)->finish(response); }, this);
    }
    bool require_system() {
        const auto *device = root_device();
        if (inspected && device && device->path == selected) return true;
        fl_alert("%s", T("Inspect the installed system first."));
        return false;
    }
    void reset_password() {
        if (!require_system() || !account->text()) return;
        std::string secret = password->value();
        if (!rescue::valid_password(secret) || secret != confirmation->value()) {
            explicit_bzero(secret.data(), secret.size());
            fl_alert("%s", T("Enter matching, nonempty passwords without colon or line breaks (maximum 512 bytes)."));
            return;
        }
        if (fl_choice(T("Reset the password for %s on %s?"), T("Cancel"), T("Reset password"), nullptr,
            account->text(), selected.c_str()) == 1) {
            secret += '\n';
            start("password", {selected, account->text()}, secret.c_str());
            password->value("");
            confirmation->value("");
        }
        explicit_bzero(secret.data(), secret.size());
    }
    void repair_boot() {
        if (!require_system() || esp.value() < 0 || static_cast<size_t>(esp.value()) >= esps.size()) return;
        const auto &efi = devices[esps[esp.value()]];
        const auto *root = root_device();
        if (fl_choice(T("Repair boot files on %s for %s? BIOS mode also writes the bootloader to %s."),
            T("Cancel"), T("Repair bootloader"), nullptr, efi.path.c_str(), selected.c_str(), root->parent.c_str()) != 1) return;
        const char *modes[] = {"uefi", "bios", "both"};
        start("boot", {selected, efi.path, modes[mode.value()]});
    }
    void check_filesystem(bool writing) {
        const auto *device = filesystem_device();
        if (!device) { fl_alert("%s", T("Select a filesystem partition.")); return; }
        if (writing && fl_choice(T("Repair %s? The filesystem checker will write corrections to this partition."),
            T("Cancel"), T("Repair filesystem"), nullptr, device->path.c_str()) != 1) return;
        start(writing ? "repair" : "check", {device->path});
        if (writing) { inspected = false; system.value(""); }
    }
    void save_report() {
        if (report_text.empty()) { fl_alert("%s", T("Collect a diagnostic report first.")); return; }
        const char *chosen = fl_file_chooser(T("Save diagnostic report"), "*.txt", "reliefrescue-report.txt");
        if (!chosen) return;
        int fd = open(chosen, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0) { fl_alert("%s\n%s", T("Choose a new file in a writable directory."), strerror(errno)); return; }
        size_t written = 0;
        int error = 0;
        while (written < report_text.size()) {
            ssize_t count = write(fd, report_text.data() + written, report_text.size() - written);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { error = count < 0 ? errno : EIO; break; }
            written += static_cast<size_t>(count);
        }
        if (!error && fsync(fd)) error = errno;
        if (::close(fd) && !error) error = errno;
        if (error) {
            unlink(chosen);
            fl_alert("%s\n%s", T("Unable to save the diagnostic report."), strerror(error));
        } else set_status(T("Diagnostic report saved."));
    }
    static void tick(void *data) {
        auto *self = static_cast<Rescue *>(data);
        for (unsigned i = 0; i < 32 && g_main_context_pending(nullptr); ++i) g_main_context_iteration(nullptr, false);
        if (self->process) {
            self->pulse += 0.02;
            if (self->pulse > 1) self->pulse = 0;
            self->progress->value(self->pulse);
        }
        Fl::repeat_timeout(0.03, tick, data);
    }
public:
    Rescue() {
        boot_help.align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_WRAP);
        mode.add("UEFI"); mode.add("BIOS"); mode.add("BIOS + UEFI"); mode.value(0);
        boot_tab.end();
        filesystem_tab = new Fl_Group(20, 150, 820, 270, T("Filesystems"));
        auto *fs_help = new Fl_Box(45, 170, 765, 55,
            T("Check an unmounted ext2/ext3/ext4 or FAT filesystem. Repair applies corrections that the official checker can handle automatically."));
        fs_help->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_WRAP);
        filesystem = new Fl_Choice(180, 245, 615, 30, T("Partition"));
        check = new Fl_Button(355, 355, 205, 36, T("Check filesystem"));
        repair = new Fl_Button(580, 355, 215, 36, T("Repair filesystem"));
        filesystem_tab->end();
        password_tab = new Fl_Group(20, 150, 820, 270, T("Account password"));
        account = new Fl_Choice(245, 185, 340, 30, T("Account"));
        password = new Fl_Secret_Input(245, 235, 340, 30, T("New password"));
        confirmation = new Fl_Secret_Input(245, 280, 340, 30, T("Confirm password"));
        password->maximum_size(512); confirmation->maximum_size(512);
        // Prevent third-party input method composition in secret fields.
        password->input_type(FL_SECRET_INPUT); confirmation->input_type(FL_SECRET_INPUT);
        reset = new Fl_Button(590, 355, 205, 36, T("Reset password"));
        password_tab->end();
        report_tab = new Fl_Group(20, 150, 820, 270, T("Diagnostics"));
        report_help = new Fl_Box(45, 175, 765, 100,
            T("Collect device information and kernel logs from the live session. After inspecting a system, its stored kernel journal is included when available. Save the report to a mounted drive or share it with ReliefShare."));
        report_help->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_WRAP);
        collect = new Fl_Button(555, 340, 240, 36, T("Collect diagnostic report"));
        report_tab->end();
        tabs.end();
        controls.end();
        window.begin();
        progress = new Fl_Progress(20, 431, 820, 8);
        progress->minimum(0); progress->maximum(1); progress->hide();
        details = new Fl_Text_Display(20, 450, 820, 140);
        details->buffer(buffer);
        details->textsize(13);
        status = new Fl_Box(20, 595, 820, 33, T("Reading available partitions…"));
        status->align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT | FL_ALIGN_WRAP);
        save = new Fl_Button(20, 634, 225, 30, T("Save diagnostic report"));
        close = new Fl_Button(710, 634, 130, 30, T("Close"));
        window.end();
        window.xclass("reliefos-reliefrescue");
        window.resizable(details);
        window.size_range(760, 560);
        int screen_x = 0, screen_y = 0, screen_width = 0, screen_height = 0;
        Fl::screen_work_area(screen_x, screen_y, screen_width, screen_height);
        window.size(std::min(860, std::max(760, screen_width - 30)),
            std::min(680, std::max(560, screen_height - 40)));
        auto callback = [](Fl_Widget *, void *data) {
            auto *self = static_cast<Rescue *>(data);
            if (!self->process) self->window.hide();
        };
        window.callback(callback, this); close->callback(callback, this);
        target.callback([](Fl_Widget *, void *data) { static_cast<Rescue *>(data)->update_target(); }, this);
        refresh.callback([](Fl_Widget *, void *data) { static_cast<Rescue *>(data)->start("scan", {}); }, this);
        inspect.callback([](Fl_Widget *, void *data) {
            auto *self = static_cast<Rescue *>(data);
            const auto *root = self->root_device();
            if (root) {
                self->update_target();
                self->start("inspect", {root->path});
            }
        }, this);
        boot.callback([](Fl_Widget *, void *data) { static_cast<Rescue *>(data)->repair_boot(); }, this);
        check->callback([](Fl_Widget *, void *data) { static_cast<Rescue *>(data)->check_filesystem(false); }, this);
        repair->callback([](Fl_Widget *, void *data) { static_cast<Rescue *>(data)->check_filesystem(true); }, this);
        reset->callback([](Fl_Widget *, void *data) { static_cast<Rescue *>(data)->reset_password(); }, this);
        collect->callback([](Fl_Widget *, void *data) {
            auto *self = static_cast<Rescue *>(data);
            self->report_text.clear();
            self->start("report", self->inspected ? std::vector<std::string>{self->selected} : std::vector<std::string>{});
        }, this);
        save->callback([](Fl_Widget *, void *data) { static_cast<Rescue *>(data)->save_report(); }, this);
        boot.deactivate(); reset->deactivate();
        reliefos_fltk::style(&window);
    }
    ~Rescue() {
        Fl::remove_timeout(tick, this);
        details->buffer(nullptr);
    }
    int run() {
        window.show();
        Fl::add_timeout(0.03, tick, this);
        start("scan", {});
        return Fl::run();
    }
};
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--worker")) {
        setenv("PATH", "/usr/bin", 1);
        setenv("LC_ALL", "C", 1);
        setlocale(LC_ALL, "C");
        umask(0077);
        return rescue::worker(argc, argv);
    }
    if (argc > 1) {
        if (argc == 2 && !strcmp(argv[1], "--help")) { puts("Usage: reliefrescue"); return 0; }
        return 2;
    }
    reliefos_fltk::init("reliefrescue");
    Rescue application;
    return application.run();
}
