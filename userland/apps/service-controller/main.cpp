// SPDX-License-Identifier: Apache-2.0
#include "../fltk_support.h"
#include "../shared/process.h"
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/fl_ask.H>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
/** Accept only concrete systemd service names, never options or unit globs. */
bool service_name(const std::string &name) {
    if (name.size() <= 8 || name.size() > 255 || name.front() == '-' ||
        name.compare(name.size() - 8, 8, ".service") ||
        name.compare(name.size() - 9, 9, "@.service") == 0)
        return false;
    return name.find_first_not_of(
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_.:@\\") == std::string::npos;
}

struct Service {
    std::string name, startup, active;
};

class Controller {
    enum class Job { Idle, Files, Running, Details, Journal, Change };
    relief::Process process_;
    Job job_ = Job::Idle;
    std::map<std::string, Service> inventory_;
    std::vector<Service> rows_;
    std::string selected_, output_, errors_, change_note_;
    bool refresh_after_change_ = false;
    Fl_Text_Buffer text_;
    Fl_Double_Window window_{900, 620, "Service Controller"};
    Fl_Hold_Browser *list_;
    Fl_Text_Display *details_;
    Fl_Box *status_;
    Fl_Button *refresh_, *inspect_, *journal_, *start_, *stop_, *restart_, *enable_, *disable_;

    void status(const char *message) { status_->copy_label(message); }

    void controls() {
        if (job_ == Job::Idle) list_->activate(); else list_->deactivate();
        if (job_ == Job::Idle) refresh_->activate(); else refresh_->deactivate();
        for (auto *button : {inspect_, journal_, start_, stop_, restart_, enable_, disable_}) {
            if (job_ == Job::Idle && !selected_.empty()) button->activate();
            else button->deactivate();
        }
    }

    /** Capture bounded text from the unprivileged systemd tools. */
    static void collect(std::string &out, const char *bytes, size_t count) {
        constexpr size_t limit = 512 * 1024;
        if (out.size() < limit) out.append(bytes, std::min(count, limit - out.size()));
    }

    bool run(Job job, const char *const argv[]) {
        if (job_ != Job::Idle) return false;
        output_.clear();
        errors_.clear();
        if (!process_.start(argv, job != Job::Change)) {
            status(T("Could not start the systemd command."));
            return false;
        }
        job_ = job;
        status(T("Working…"));
        controls();
        Fl::add_timeout(.05, pump, this);
        return true;
    }

    void show_inventory() {
        list_->clear();
        rows_.clear();
        for (const auto &[name, service] : inventory_) {
            const std::string row = name + "\t" + service.startup + "\t" + service.active;
            rows_.push_back(service);
            list_->add(row.c_str());
            if (name == selected_) list_->value(static_cast<int>(rows_.size()));
        }
        if (!list_->value()) selected_.clear();
        status(rows_.empty() ? T("No services found.") : T("System services loaded."));
        controls();
    }

    void parse(bool files) {
        std::istringstream lines(output_);
        for (std::string line; std::getline(lines, line);) {
            std::istringstream columns(line);
            std::string name, a, b;
            if (!(columns >> name >> a) || !service_name(name)) continue;
            if (!files && !(columns >> b)) continue;
            auto &entry = inventory_[name];
            entry.name = name;
            if (files) entry.startup = a;
            else entry.active = b;
        }
    }

    void finished(bool ok) {
        Job completed = job_;
        job_ = Job::Idle;
        if (completed == Job::Files && ok) {
            parse(true);
            const char *argv[] = {"/usr/bin/systemctl", "--system", "--no-pager",
                "--no-legend", "--plain", "--full", "list-units", "--all", "--type=service", nullptr};
            if (run(Job::Running, argv)) return;
            ok = false;
        } else if (completed == Job::Running && ok) {
            parse(false);
            show_inventory();
            if (refresh_after_change_) {
                status(T("Service operation completed."));
                refresh_after_change_ = false;
            }
            if (!selected_.empty() && !change_note_.empty()) {
                text_.text(change_note_.c_str());
                change_note_.clear();
            }
        } else if (completed == Job::Change && ok) {
            change_note_ = output_ + errors_;
            text_.text(change_note_.c_str());
            refresh_after_change_ = true;
            refresh();
            return;
        } else if (completed == Job::Details || completed == Job::Journal) {
            text_.text((output_ + errors_).c_str());
            if (ok) status(T("Service information loaded."));
        }
        if (!ok) {
            refresh_after_change_ = false;
            change_note_.clear();
            text_.text((output_ + errors_).c_str());
            status(T("The systemd command failed. See the output below."));
        }
        controls();
    }

    static void pump(void *data) {
        auto &self = *static_cast<Controller *>(data);
        auto &p = self.process_;
        p.step();
        size_t length = p.output_size();
        collect(self.output_, p.output(), length);
        p.consume_output(length);
        length = p.errors_size();
        collect(self.errors_, p.errors(), length);
        p.consume_errors(length);
        if (p.running()) {
            Fl::repeat_timeout(.05, pump, data);
            return;
        }
        if (p.exec_error()) {
            self.errors_ += strerror(p.exec_error());
            self.errors_ += '\n';
        }
        self.finished(!p.exit_code() && !p.exec_error() && !p.truncated());
    }

    void refresh() {
        inventory_.clear();
        const char *argv[] = {"/usr/bin/systemctl", "--system", "--no-pager",
            "--no-legend", "--full", "list-unit-files", "--type=service", nullptr};
        if (!run(Job::Files, argv)) refresh_after_change_ = false;
    }

    void inspect(bool journal) {
        if (selected_.empty()) return;
        const char *systemctl[] = {"/usr/bin/systemctl", "--system", "--no-pager", "show",
            "--property=Id,Description,LoadState,ActiveState,SubState,UnitFileState,FragmentPath,MainPID,Result",
            "--", selected_.c_str(), nullptr};
        const char *journalctl[] = {"/usr/bin/journalctl", "--no-pager", "--lines=100",
            "--output=short-iso", "--unit", selected_.c_str(), nullptr};
        run(journal ? Job::Journal : Job::Details, journal ? journalctl : systemctl);
    }

    void change(const char *verb) {
        if (!service_name(selected_)) return;
        if (fl_choice("%s\n\n%s", T("Cancel"), T("Continue"), nullptr,
                T("Apply this change to the selected system service?"), selected_.c_str()) != 1)
            return;
        // systemctl keeps the caller identity and requests authorization via
        // systemd's standard polkit actions. No root UI or shell is involved.
        const char *argv[] = {"/usr/bin/systemctl", "--system", "--no-pager", verb, "--",
            selected_.c_str(), nullptr};
        run(Job::Change, argv);
    }

public:
    Controller() {
        window_.xclass("reliefos-service-controller");
        list_ = new Fl_Hold_Browser(14, 47, 872, 245);
        list_->format_char('\0');
        static const int widths[] = {440, 155, 0};
        list_->column_widths(widths);
        auto *header = new Fl_Box(14, 13, 872, 26, T("Service / startup state / active state"));
        header->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        refresh_ = new Fl_Button(14, 306, 100, 34, T("Reload"));
        inspect_ = new Fl_Button(121, 306, 101, 34, T("Details"));
        journal_ = new Fl_Button(229, 306, 102, 34, T("Journal"));
        start_ = new Fl_Button(350, 306, 94, 34, T("Start"));
        stop_ = new Fl_Button(451, 306, 94, 34, T("Stop"));
        restart_ = new Fl_Button(552, 306, 94, 34, T("Restart"));
        enable_ = new Fl_Button(661, 306, 106, 34, T("Enable"));
        disable_ = new Fl_Button(774, 306, 109, 34, T("Disable"));
        status_ = new Fl_Box(14, 351, 872, 27);
        status_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        details_ = new Fl_Text_Display(14, 389, 872, 216);
        details_->buffer(&text_);
        window_.resizable(details_);
        window_.size_range(900, 565);
        window_.end();
        reliefos_fltk::style(&window_);
        refresh_->callback([](Fl_Widget *, void *data) { static_cast<Controller *>(data)->refresh(); }, this);
        list_->callback([](Fl_Widget *, void *data) {
            auto &self = *static_cast<Controller *>(data);
            const int row = self.list_->value() - 1;
            if (self.job_ == Job::Idle) {
                self.selected_ = row >= 0 && static_cast<size_t>(row) < self.rows_.size()
                    ? self.rows_[row].name : "";
                self.controls();
            }
        }, this);
        auto detail = [](Fl_Widget *button, void *data) {
            auto &self = *static_cast<Controller *>(data);
            self.inspect(button == self.journal_);
        };
        inspect_->callback(detail, this);
        journal_->callback(detail, this);
        auto mutate = [](Fl_Widget *button, void *data) {
            auto &self = *static_cast<Controller *>(data);
            self.change(button == self.start_ ? "start" : button == self.stop_ ? "stop" :
                button == self.restart_ ? "restart" : button == self.enable_ ? "enable" : "disable");
        };
        for (auto *button : {start_, stop_, restart_, enable_, disable_}) button->callback(mutate, this);
        window_.callback([](Fl_Widget *widget, void *data) {
            if (static_cast<Controller *>(data)->job_ != Job::Change) widget->hide();
        }, this);
    }

    ~Controller() { Fl::remove_timeout(pump, this); }
    void show() { window_.show(); refresh(); }
};
}

int main() {
    reliefos_fltk::init("service-controller");
    Controller window;
    window.show();
    return Fl::run();
}
