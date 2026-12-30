// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include "../fltk_support.h"
#include "../shared/process.h"
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Menu_Button.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/Fl_Table_Row.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <pthread.h>
#include <sstream>
#include <sys/utsname.h>
#include <unistd.h>

namespace {
const Fl_Color Accent = fl_rgb_color(33, 104, 180);
std::string executable;
std::string translated(const char *value) { return gettext(value); }
std::string warning_text(const std::string &text) {
    const std::string prefix = "Device bus unavailable";
    if (text.compare(0, prefix.size(), prefix) == 0) return std::string(T("Device bus unavailable")) + text.substr(prefix.size());
    return gettext(text.c_str());
}
std::string value_or_unknown(const std::string &value) { return value.empty() ? T("Unavailable") : value; }
void property(std::string &text, const char *name, const std::string &value) {
    text += std::string(gettext(name)) + "  " + value_or_unknown(value) + "\n";
}
std::string property_text(const rd::Properties &values) {
    std::string text;
    for (const auto &entry : values) text += entry.first + "\n" + entry.second + "\n\n";
    return text;
}
std::string device_summary(const rd::Device &device) {
    std::string text;
    property(text, "Device", device.name);
    property(text, "Category", translated(rd::category_name(device.category)));
    property(text, "Bus", device.bus);
    property(text, "Identifier", device.id);
    property(text, "Status", translated(rd::binding_name(device.binding)));
    property(text, "Driver", device.driver);
    property(text, "Module", device.module);
    property(text, "Sysfs path", device.path);
    property(text, "Modalias", device.modalias);
    if (device.binding == rd::Binding::Unbound)
        text += "\n" + std::string(T("The kernel reports no bound driver. Some system devices operate without a dedicated driver.")) + "\n";
    if (device.binding == rd::Binding::Unreported)
        text += "\n" + std::string(T("The kernel's binding information is unavailable for this device.")) + "\n";
    text += "\n" + std::string(T("Available actions follow the kernel's exported sysfs controls.")) + "\n";
    return text;
}
std::string driver_summary(const rd::Driver &driver) {
    std::string text;
    property(text, "Driver", driver.name);
    property(text, "Bus", driver.bus);
    property(text, "Module", driver.module);
    property(text, "Type", driver.loaded_module ? T("Loaded module") : driver.bus.empty() ? T("Module interface") : T("Kernel driver"));
    property(text, "Bound devices", std::to_string(driver.devices));
    property(text, "Sysfs path", driver.path);
    return text;
}
std::string report(const rd::Inventory &inventory) {
    utsname info{};
    uname(&info);
    std::string text = "ReliefDriver\n" + std::string(info.sysname) + " " + info.release + " " + info.machine + "\n\n";
    for (const char *key : {"sys_vendor", "product_name", "bios_version"}) {
        auto value = rd::read_text(std::string("/sys/class/dmi/id/") + key);
        if (!value.empty()) text += std::string(key) + "  " + value + "\n";
    }
    for (const auto &warning : inventory.warnings) text += "\n" + warning_text(warning);
    text += "\n\n" + std::string(T("Devices")) + "\n\n";
    for (const auto &device : inventory.devices)
        text += device_summary(device) + "\n" + property_text(rd::attributes(device)) + rd::resources(device) + "\n";
    text += std::string(T("Drivers")) + "\n\n";
    for (const auto &driver : inventory.drivers) text += driver_summary(driver) + "\n";
    return text;
}
struct Row { std::string cells[4]; size_t index; };
class DeviceTable : public Fl_Table_Row {
public:
    std::vector<Row> entries;
    const char *headings[4]{};
    DeviceTable(int x, int y, int w, int h) : Fl_Table_Row(x, y, w, h) {
        cols(4); col_header(1); col_header_height(32); col_resize(1);
        row_header(0); row_height_all(32); type(SELECT_SINGLE); when(FL_WHEN_RELEASE);
        col_width(0, 340); col_width(1, 80); col_width(2, 160); col_width(3, 300);
        color(FL_WHITE); selection_color(Accent); end();
    }
    void draw_cell(TableContext context, int row, int column, int x, int y, int w, int h) override {
        if (context != CONTEXT_COL_HEADER && context != CONTEXT_CELL) return;
        fl_push_clip(x, y, w, h);
        const bool header = context == CONTEXT_COL_HEADER;
        const bool selected = !header && row_selected(row);
        fl_color(header ? fl_rgb_color(235, 239, 244) : selected ? Accent : row % 2 ? fl_rgb_color(247, 249, 251) : FL_WHITE);
        fl_rectf(x, y, w, h);
        fl_color(selected ? FL_WHITE : fl_rgb_color(39, 51, 66));
        fl_font(header ? FL_HELVETICA_BOLD : FL_HELVETICA, 14);
        const char *label = header ? headings[column] : entries[static_cast<size_t>(row)].cells[column].c_str();
        if (label) fl_draw(label, x + 10, y, w - 18, h, FL_ALIGN_LEFT);
        fl_color(fl_rgb_color(225, 230, 236));
        fl_line(x, y + h - 1, x + w, y + h - 1);
        fl_pop_clip();
    }
};

class App {
    rd::Inventory inventory_, pending_;
    pthread_t scanner_{};
    std::atomic<bool> scanned_{false};
    bool scanning_ = false, busy_ = false, restart_ = false, changed_ = false, close_when_done_ = false;
    int next_language_ = 0, sort_column_ = 0;
    bool descending_ = false;
    std::string selected_path_, selected_module_, pending_detach_path_, pending_detach_driver_, pending_detach_identity_;
    std::map<std::string, std::pair<std::string, std::string>> detached_;
    relief::Process process_;
    std::string output_, errors_;
    double last_scan_ = 0;
    Fl_Text_Buffer overview_text_, properties_text_, resources_text_, driver_text_, output_text_;
    Fl_Double_Window window_{1180, 820, "ReliefDriver"};
    Fl_Hold_Browser *categories_;
    DeviceTable *table_;
    Fl_Choice *view_, *filter_, *language_;
    Fl_Input *search_;
    Fl_Check_Button *virtual_, *automatic_;
    Fl_Box *status_;
    Fl_Button *refresh_, *rescan_, *export_, *copy_, *logs_;
    Fl_Menu_Button *device_actions_, *module_actions_;
    Fl_Tabs *tabs_;
    Fl_Group *output_tab_;

    static double now() { timespec t{}; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
    void status(const std::string &message) { status_->copy_label(message.c_str()); }
    const rd::Device *device() const {
        for (const auto &entry : table_->entries)
            if (entry.index < inventory_.devices.size() && view_->value() == 0 &&
                inventory_.devices[entry.index].path == selected_path_) return &inventory_.devices[entry.index];
        return nullptr;
    }
    const rd::Driver *driver() const {
        if (!view_->value()) return nullptr;
        for (const auto &item : inventory_.drivers) if (item.path == selected_path_) return &item;
        return nullptr;
    }
    std::string selected_text() const {
        if (const auto *item = device()) return device_summary(*item) + "\n" + property_text(rd::attributes(*item)) + rd::resources(*item);
        if (const auto *item = driver()) return driver_summary(*item) + "\n" + rd::module_details(item->module);
        return {};
    }
    static void *scan_thread(void *data) {
        auto &app = *static_cast<App *>(data);
        app.pending_ = rd::scan();
        app.scanned_.store(true, std::memory_order_release);
        return nullptr;
    }
    void refresh() {
        if (scanning_ || busy_) return;
        scanned_.store(false, std::memory_order_relaxed);
        int error = pthread_create(&scanner_, nullptr, scan_thread, this);
        if (error) { status(std::string(T("Could not scan devices.")) + " " + strerror(error)); return; }
        scanning_ = true;
        status(T("Scanning hardware…"));
        controls();
    }
    void categories() {
        int previous = categories_->value();
        categories_->clear();
        std::string all = std::string(T("All categories")) + " (" + std::to_string(inventory_.devices.size()) + ")";
        categories_->add(all.c_str());
        for (int index = 0; index < static_cast<int>(rd::Category::Count); ++index) {
            auto category = static_cast<rd::Category>(index);
            size_t count = 0;
            for (const auto &item : inventory_.devices) if (item.category == category) ++count;
            const std::string line = translated(rd::category_name(category)) + " (" + std::to_string(count) + ")";
            categories_->add(line.c_str());
        }
        categories_->value(previous ? previous : 1);
    }
    void fill() {
        table_->entries.clear();
        const std::string query = search_->value();
        if (view_->value()) {
            categories_->deactivate(); filter_->deactivate(); virtual_->deactivate();
            for (size_t index = 0; index < inventory_.drivers.size(); ++index) {
                const auto &item = inventory_.drivers[index];
                if (!rd::matches(item, query)) continue;
                table_->entries.push_back({{item.name, item.bus, value_or_unknown(item.module),
                    item.loaded_module ? T("Loaded module") : item.bus.empty() ? T("Module interface") : T("Kernel driver")}, index});
            }
        } else {
            categories_->activate(); filter_->activate(); virtual_->activate();
            for (size_t index = 0; index < inventory_.devices.size(); ++index) {
                const auto &item = inventory_.devices[index];
                if (!rd::matches(item, query) || (!virtual_->value() && item.virtual_device)) continue;
                if (categories_->value() > 1 && static_cast<int>(item.category) != categories_->value() - 2) continue;
                if ((filter_->value() == 1 && item.binding != rd::Binding::Unbound) ||
                    (filter_->value() == 2 && item.binding != rd::Binding::Bound) ||
                    (filter_->value() == 3 && item.binding != rd::Binding::Unreported)) continue;
                table_->entries.push_back({{item.name, item.bus, value_or_unknown(item.driver), translated(rd::binding_name(item.binding))}, index});
            }
        }
        table_->headings[0] = view_->value() ? T("Driver") : T("Device");
        table_->headings[1] = T("Bus");
        table_->headings[2] = view_->value() ? T("Module") : T("Driver");
        table_->headings[3] = T("Status");
        std::stable_sort(table_->entries.begin(), table_->entries.end(), [&](const Row &a, const Row &b) {
            return descending_ ? a.cells[sort_column_] > b.cells[sort_column_] : a.cells[sort_column_] < b.cells[sort_column_];
        });
        table_->rows(static_cast<int>(table_->entries.size()));
        table_->select_all_rows(0);
        bool retained = false;
        for (size_t row = 0; row < table_->entries.size(); ++row) {
            const size_t index = table_->entries[row].index;
            const std::string &path = view_->value() ? inventory_.drivers[index].path : inventory_.devices[index].path;
            if (path == selected_path_) { table_->select_row(static_cast<int>(row)); retained = true; }
        }
        if (!retained) selected_path_.clear();
        table_->redraw();
        details();
        if (!busy_ && !scanning_) {
            std::string summary = std::to_string(table_->entries.size()) + " " + T("items shown") + "    " +
                std::to_string(inventory_.devices.size()) + " " + T("devices") + "    " +
                std::to_string(inventory_.drivers.size()) + " " + T("drivers");
            if (!inventory_.warnings.empty()) summary += "    " + std::string(T("Some hardware interfaces are unavailable. See Overview."));
            status(summary);
        }
    }
    void table_selected() {
        if (table_->callback_context() == Fl_Table::CONTEXT_COL_HEADER) {
            int column = table_->callback_col();
            if (column < 0 || column > 3) return;
            if (sort_column_ == column) descending_ = !descending_;
            else { sort_column_ = column; descending_ = false; }
            fill(); return;
        }
        const int row = table_->callback_row();
        if (row < 0 || static_cast<size_t>(row) >= table_->entries.size()) return;
        size_t index = table_->entries[static_cast<size_t>(row)].index;
        selected_path_ = view_->value() ? inventory_.drivers[index].path : inventory_.devices[index].path;
        details();
    }
    void details() {
        selected_module_.clear();
        std::string overview, properties, resource, module;
        if (const auto *item = device()) {
            overview = device_summary(*item);
            properties = property_text(rd::attributes(*item));
            resource = rd::resources(*item);
            selected_module_ = item->module;
        } else if (const auto *item = driver()) {
            overview = driver_summary(*item);
            selected_module_ = item->module;
            for (const auto &device : inventory_.devices) {
                if ((!item->bus.empty() && device.bus == item->bus && device.driver == item->name) ||
                    (!item->module.empty() && device.module == item->module))
                    properties += device.name + "\n" + device.path + "\n\n";
            }
        } else {
            utsname system{}; uname(&system);
            overview = std::string(system.sysname) + " " + system.release + "\n\n" +
                T("Select a device or driver to inspect its details.");
            for (const auto &warning : inventory_.warnings) overview += "\n\n" + warning_text(warning);
            overview += "\n\n" + std::string(T("The inventory contains devices exposed by the running kernel through sysfs."));
        }
        module = rd::module_details(selected_module_);
        overview_text_.text(overview.c_str());
        properties_text_.text(properties.empty() ? T("No additional information is available.") : properties.c_str());
        resources_text_.text(resource.empty() ? T("Resource information is unavailable for this device.") : resource.c_str());
        driver_text_.text(module.empty() ? T("Select a loadable module to inspect its metadata. Built-in drivers are managed by the kernel.") : module.c_str());
        controls();
    }
    void action_enabled(Fl_Menu_Button *menu, int index, bool enabled) {
        menu->mode(index, enabled && !busy_ && !scanning_ ? 0 : FL_MENU_INACTIVE);
    }
    void controls() {
        if (!busy_ && !scanning_) refresh_->activate(); else refresh_->deactivate();
        if (!busy_ && rd::exists("/sys/bus/pci/rescan")) rescan_->activate(); else rescan_->deactivate();
        if (!busy_) logs_->activate(); else logs_->deactivate();
        if (!selected_path_.empty()) copy_->activate(); else copy_->deactivate();
        const auto *item = device();
        bool addressable = item && rd::valid_component(item->bus) && rd::valid_component(item->id) &&
            rd::canonical("/sys/bus/" + item->bus + "/devices/" + item->id) == item->path;
        action_enabled(device_actions_, 0,
            addressable && item->binding != rd::Binding::Bound && rd::exists("/sys/bus/" + item->bus + "/drivers_probe"));
        action_enabled(device_actions_, 1,
            addressable && rd::exists(item->path + "/driver/unbind"));
        action_enabled(device_actions_, 2,
            addressable && item->binding != rd::Binding::Bound && rd::exists("/sys/bus/" + item->bus + "/drivers"));
        action_enabled(device_actions_, 3,
            addressable && rd::exists(item->path + "/power/control"));
        action_enabled(device_actions_, 4,
            addressable && rd::exists(item->path + "/power/control"));
        action_enabled(module_actions_, 0, item && !item->modalias.empty());
        action_enabled(module_actions_, 1, rd::valid_module(selected_module_));
        action_enabled(module_actions_, 2, true);
        const auto *selected = driver();
        action_enabled(module_actions_, 3,
            selected && selected->loaded_module && rd::valid_module(selected_module_));
    }
    bool run(const std::vector<std::string> &arguments, bool privileged, bool change) {
        if (busy_ || scanning_) return false;
        std::vector<std::string> command;
        if (privileged && geteuid() != 0) {
            setenv("SUDO_ASKPASS", "/usr/libexec/reliefos/reliefdriver-askpass", 1);
            command = {"/usr/bin/sudo", "-A", "--"};
        }
        command.insert(command.end(), arguments.begin(), arguments.end());
        std::vector<const char *> argv;
        for (const auto &arg : command) argv.push_back(arg.c_str());
        argv.push_back(nullptr);
        output_.clear(); errors_.clear();
        if (!process_.start(argv.data(), !change)) { status(T("Could not start the command.")); return false; }
        busy_ = true;
        changed_ = change;
        output_text_.text(T("Working…"));
        tabs_->value(output_tab_);
        status(privileged ? T("Waiting for sudo authorization or the driver operation…") : T("Reading system information…"));
        controls();
        return true;
    }
    bool confirm(const std::string &message) {
        return fl_choice("%s", T("Cancel"), T("Continue"), nullptr, message.c_str()) == 1;
    }
    void device_action(const char *action) {
        const auto *selection = device();
        if (!selection || busy_ || scanning_) return;
        // Modal dialogs run a nested event loop. Retain the selected identity
        // while hotplug or an automatic refresh can replace the inventory.
        const rd::Device snapshot = *selection;
        const auto *item = &snapshot;
        std::string driver = item->driver;
        const std::string operation = action;
        if (operation == "bind") {
            auto saved = detached_.find(item->path);
            std::string previous;
            if (saved != detached_.end() && saved->second.first == item->identity) previous = saved->second.second;
            const char *input = fl_input("%s", previous.c_str(), T("Registered driver name"));
            if (!input) return;
            driver = input;
            if (!rd::valid_component(driver) || !rd::exists("/sys/bus/" + item->bus + "/drivers/" + driver + "/bind")) {
                fl_alert("%s", T("Choose an existing driver with a bind control on this device bus.")); return;
            }
        }
        std::string warning = operation == "unbind" ? T("Unbinding may interrupt storage, networking or input. Continue with this device?") :
            T("Apply this device operation?");
        if (!confirm(warning + "\n\n" + item->name + "\n" + item->path)) return;
        pending_detach_path_.clear(); pending_detach_driver_.clear();
        if (run({executable, "--admin", operation, item->bus, item->id, item->path, item->identity, driver}, true, true) && operation == "unbind") {
            pending_detach_path_ = item->path;
            pending_detach_driver_ = driver;
            pending_detach_identity_ = item->identity;
        }
    }
    void load() {
        const char *input = fl_input("%s", selected_module_.c_str(), T("Module name"));
        if (!input) return;
        std::string name(input);
        if (!rd::valid_module(name)) { fl_alert("%s", T("Invalid module name.")); return; }
        if (confirm(std::string(T("Load this module using the system modprobe configuration?")) + "\n\n" + name))
            run({executable, "--admin", "load", name}, true, true);
    }
    void unload() {
        if (!rd::valid_module(selected_module_)) return;
        const std::string module = selected_module_;
        if (confirm(std::string(T("Unload this module? The kernel will reject removal while it is in use.")) + "\n\n" + module))
            run({executable, "--admin", "unload", module}, true, true);
    }
    void resolve() {
        const auto *item = device();
        if (item && !item->modalias.empty()) run({"/usr/bin/modprobe", "--resolve-alias", "--", item->modalias}, false, false);
    }
    void modinfo() {
        if (rd::valid_module(selected_module_)) run({"/usr/bin/modinfo", "--", selected_module_}, false, false);
    }
    void rescan() {
        if (confirm(T("Ask the PCI bus to discover additional hardware?"))) run({executable, "--admin", "rescan-pci"}, true, true);
    }
    void logs() { run({executable, "--admin", "logs"}, true, false); }
    void export_report() {
        const char *chosen = fl_file_chooser(T("Export hardware report"), "*.txt", "reliefdriver-report.txt");
        if (!chosen) return;
        const std::string path(chosen);
        if (rd::exists(path) && !confirm(T("Replace the existing report file?"))) return;
        std::string error;
        if (rd::save_report(path, report(inventory_), error)) status(T("Hardware report saved."));
        else fl_alert("%s\n%s", T("Could not save the hardware report."), error.c_str());
    }
    static void collect(std::string &buffer, const char *bytes, size_t count) {
        constexpr size_t limit = 1024 * 1024;
        if (buffer.size() < limit) buffer.append(bytes, std::min(count, limit - buffer.size()));
    }
    void pump() {
        if (scanning_ && scanned_.load(std::memory_order_acquire)) {
            pthread_join(scanner_, nullptr);
            scanning_ = false;
            inventory_ = std::move(pending_);
            last_scan_ = now();
            categories(); fill();
        }
        if (busy_) {
            process_.step();
            collect(output_, process_.output(), process_.output_size());
            collect(errors_, process_.errors(), process_.errors_size());
            process_.consume_output(process_.output_size());
            process_.consume_errors(process_.errors_size());
            if (!process_.running()) {
                busy_ = false;
                const bool ok = !process_.exit_code() && !process_.exec_error() && !process_.truncated();
                if (process_.exec_error()) errors_ += std::string(strerror(process_.exec_error())) + "\n";
                if (ok && !pending_detach_path_.empty()) {
                    detached_[pending_detach_path_] = {pending_detach_identity_, pending_detach_driver_};
                }
                pending_detach_path_.clear(); pending_detach_driver_.clear();
                std::string text = std::string(ok ? T("Operation completed.") : T("Operation failed. See the system output below.")) + "\n\n" + output_ + errors_;
                if (output_.size() >= 1024 * 1024 || errors_.size() >= 1024 * 1024) text += "\n" + std::string(T("Output was truncated."));
                output_text_.text(text.c_str());
                status(ok ? T("Operation completed.") : T("Operation failed. See the system output below."));
                controls();
                if (close_when_done_) { window_.hide(); return; }
                if (changed_) { changed_ = false; refresh(); }
            }
        }
        if (automatic_->value() && !busy_ && !scanning_ && now() - last_scan_ >= 5) refresh();
    }
    static void timer(void *data) {
        auto &app = *static_cast<App *>(data);
        app.pump();
        Fl::repeat_timeout(.1, timer, data);
    }
    Fl_Group *text_tab(const char *label, Fl_Text_Buffer &buffer) {
        auto *group = new Fl_Group(242, 456, 920, 282, label);
        auto *display = new Fl_Text_Display(250, 464, 904, 264);
        display->buffer(&buffer); display->textfont(FL_COURIER); display->textsize(14);
        display->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
        group->resizable(display); group->end();
        return group;
    }
public:
    explicit App(int language) : next_language_(language) {
        window_.color(fl_rgb_color(245, 247, 250));
        window_.size_range(1000, 680);
        auto *title = new Fl_Box(18, 12, 400, 36, "ReliefDriver");
        title->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE); title->labelfont(FL_HELVETICA_BOLD); title->labelsize(25); title->labelcolor(Accent);
        auto *subtitle = new Fl_Box(20, 50, 800, 26, T("Devices and kernel drivers"));
        subtitle->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE); subtitle->labelcolor(fl_rgb_color(85, 99, 117));
        refresh_ = new Fl_Button(20, 88, 105, 34, T("Refresh"));
        rescan_ = new Fl_Button(135, 88, 140, 34, T("Rescan PCI…"));
        export_ = new Fl_Button(285, 88, 145, 34, T("Export report…"));
        copy_ = new Fl_Button(440, 88, 145, 34, T("Copy details"));
        logs_ = new Fl_Button(595, 88, 155, 34, T("Kernel log…"));
        language_ = new Fl_Choice(986, 28, 174, 32);
        language_->add("English"); language_->add("简体中文"); language_->add("日本語"); language_->value(language);
        categories_ = new Fl_Hold_Browser(20, 158, 206, 580);
        categories_->textsize(14); categories_->format_char(0); categories_->color(FL_WHITE); categories_->selection_color(Accent);
        view_ = new Fl_Choice(242, 126, 136, 28);
        view_->add(T("Devices")); view_->add(T("Drivers")); view_->value(0);
        search_ = new Fl_Input(468, 126, 348, 28, T("Search"));
        search_->when(FL_WHEN_CHANGED);
        filter_ = new Fl_Choice(832, 126, 330, 28);
        for (const char *label : {T("All binding states"), T("No bound driver"), T("Driver bound"), T("Binding information unavailable")}) filter_->add(label);
        filter_->value(0);
        table_ = new DeviceTable(242, 158, 920, 254);
        tabs_ = new Fl_Tabs(242, 426, 920, 312);
        text_tab(T("Overview"), overview_text_);
        text_tab(T("Properties"), properties_text_);
        text_tab(T("Resources"), resources_text_);
        text_tab(T("Module"), driver_text_);
        output_tab_ = text_tab(T("Operation output"), output_text_);
        tabs_->end();
        device_actions_ = new Fl_Menu_Button(242, 750, 210, 32, T("Device actions"));
        module_actions_ = new Fl_Menu_Button(466, 750, 210, 32, T("Module actions"));
        device_actions_->add(T("Probe for a driver"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->device_action("probe"); }, this);
        device_actions_->add(T("Unbind driver…"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->device_action("unbind"); }, this);
        device_actions_->add(T("Bind registered driver…"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->device_action("bind"); }, this);
        device_actions_->add(T("Allow runtime power saving"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->device_action("power-auto"); }, this);
        device_actions_->add(T("Keep runtime power on"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->device_action("power-on"); }, this);
        module_actions_->add(T("Find matching modules"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->resolve(); }, this);
        module_actions_->add(T("Module metadata"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->modinfo(); }, this);
        module_actions_->add(T("Load module…"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->load(); }, this);
        module_actions_->add(T("Unload module…"), 0, [](Fl_Widget *, void *p) { static_cast<App *>(p)->unload(); }, this);
        virtual_ = new Fl_Check_Button(698, 750, 230, 32, T("Show virtual devices"));
        virtual_->value(1);
        automatic_ = new Fl_Check_Button(20, 750, 206, 32, T("Auto refresh"));
        status_ = new Fl_Box(20, 787, 1142, 26);
        status_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE); status_->labelsize(13);
        refresh_->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->refresh(); }, this);
        rescan_->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->rescan(); }, this);
        export_->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->export_report(); }, this);
        copy_->callback([](Fl_Widget *, void *p) {
            auto &app = *static_cast<App *>(p);
            const auto text = app.selected_text();
            if (text.size() <= INT_MAX) Fl::copy(text.data(), static_cast<int>(text.size()), 1);
            app.status(T("Details copied."));
        }, this);
        logs_->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->logs(); }, this);
        table_->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->table_selected(); }, this);
        for (auto *widget : {static_cast<Fl_Widget *>(view_), static_cast<Fl_Widget *>(filter_),
                static_cast<Fl_Widget *>(categories_), static_cast<Fl_Widget *>(search_), static_cast<Fl_Widget *>(virtual_)})
            widget->callback([](Fl_Widget *, void *p) { static_cast<App *>(p)->fill(); }, this);
        language_->callback([](Fl_Widget *, void *p) {
            auto &app = *static_cast<App *>(p);
            if (app.busy_) { app.language_->value(app.next_language_); return; }
            app.next_language_ = app.language_->value(); app.restart_ = true; app.window_.hide();
        }, this);
        window_.callback([](Fl_Widget *, void *p) {
            auto &app = *static_cast<App *>(p);
            if (app.busy_) {
                if (app.confirm(T("An operation is active. Close the window after it finishes?"))) {
                    app.close_when_done_ = true;
                    app.status(T("Waiting for the active operation to finish…"));
                }
                return;
            }
            app.window_.hide();
        }, this);
        window_.end();
        reliefos_fltk::style(&window_);
        // Keep fixed navigation and controls legible while the user enlarges
        // the window. The details pane receives the additional space.
        window_.resizable(tabs_);
        categories(); fill();
        Fl::add_timeout(.1, timer, this);
    }
    ~App() {
        Fl::remove_timeout(timer, this);
        if (scanning_) pthread_join(scanner_, nullptr);
    }
    void show() {
        int x, y, width, height;
        Fl::screen_work_area(x, y, width, height);
        window_.size(std::max(1000, std::min(1180, width - 24)), std::max(680, std::min(820, height - 48)));
        window_.show();
        refresh();
    }
    bool restart() const { return restart_; }
    int language() const { return next_language_; }
};

void select_language(int language) {
    static const char *names[] = {"en_US.UTF-8", "zh_CN.UTF-8", "ja_JP.UTF-8"};
    static const char *catalogs[] = {"en_US", "zh_CN", "ja_JP"};
    setenv("LANGUAGE", catalogs[language], 1);
    setlocale(LC_MESSAGES, "C");
    if (!setlocale(LC_MESSAGES, names[language])) setlocale(LC_MESSAGES, "C.UTF-8");
    reliefos_fltk::translate_dialogs();
}
int askpass() {
    Fl_Double_Window dialog(480, 204, "ReliefDriver — sudo");
    auto *prompt = new Fl_Box(20, 16, 440, 50, T("Enter your password to authorize this driver operation."));
    prompt->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    Fl_Secret_Input input(20, 80, 440, 32);
    Fl_Button cancel(234, 144, 106, 34, T("Cancel"));
    Fl_Button accept(354, 144, 106, 34, T("Authorize"));
    bool accepted = false;
    accept.callback([](Fl_Widget *, void *p) { *static_cast<bool *>(p) = true; Fl::first_window()->hide(); }, &accepted);
    cancel.callback([](Fl_Widget *, void *) { Fl::first_window()->hide(); });
    input.when(FL_WHEN_ENTER_KEY_ALWAYS);
    input.callback([](Fl_Widget *, void *p) { *static_cast<bool *>(p) = true; Fl::first_window()->hide(); }, &accepted);
    dialog.end(); dialog.set_modal(); reliefos_fltk::style(&dialog); dialog.show(); input.take_focus();
    Fl::run();
    int result = 1;
    if (accepted) result = printf("%s\n", input.value()) >= 0 && fflush(stdout) == 0 ? 0 : 1;
    input.value("");
    return result;
}
} // namespace
int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "--admin")) return rd::admin_main(argc, argv);
    int language = 0;
    const char *environment = getenv("LANGUAGE");
    if (!environment || !*environment) environment = getenv("LC_ALL");
    if (!environment || !*environment) environment = getenv("LC_MESSAGES");
    if (!environment || !*environment) environment = getenv("LANG");
    if (environment && !strncmp(environment, "zh", 2)) language = 1;
    if (environment && !strncmp(environment, "ja", 2)) language = 2;
    bool password = false, print_report = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--askpass")) password = true;
        else if (!strcmp(argv[i], "--report")) print_report = true;
        else if (!strcmp(argv[i], "--language=en")) language = 0;
        else if (!strcmp(argv[i], "--language=zh_CN")) language = 1;
        else if (!strcmp(argv[i], "--language=ja_JP")) language = 2;
        else {
            puts("Usage: reliefdriver [--language=en|zh_CN|ja_JP] [--report]");
            return !strcmp(argv[i], "--help") ? 0 : 2;
        }
    }
    if (password && (print_report || argc != 2)) return 2;
    executable = rd::canonical("/proc/self/exe");
    if (executable.empty()) executable = "/usr/bin/reliefdriver";
    if (print_report) {
        setlocale(LC_ALL, "");
        bindtextdomain("reliefdriver", RELIEFOS_LAYOUT_LOCALE);
        bind_textdomain_codeset("reliefdriver", "UTF-8");
        textdomain("reliefdriver");
    } else reliefos_fltk::init("reliefdriver");
    select_language(language);
    if (password) return askpass();
    if (print_report) { const auto text = report(rd::scan()); return fwrite(text.data(), 1, text.size(), stdout) == text.size() ? 0 : 1; }
    for (;;) {
        App app(language);
        app.show();
        Fl::run();
        if (!app.restart()) break;
        language = app.language();
        select_language(language);
    }
    return 0;
}
