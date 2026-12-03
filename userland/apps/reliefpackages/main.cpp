#include "../fltk_support.h"
#include "../shared/process.h"
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/fl_ask.H>
#include <alpm.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
constexpr unsigned ResultLimit = 250;
constexpr int LogLimit = 100 * 1024;

/** @brief Read a fixed pacman-conf query without accepting command input from the UI. */
std::vector<std::string> pacman_config(const char *command)
{
    std::vector<std::string> answer;
    FILE *reader = popen(command, "r");
    if (!reader) return answer;
    char line[4096];
    while (fgets(line, sizeof(line), reader)) {
        std::string value(line);
        if (value.empty() || value.back() != '\n') break;
        value.pop_back();
        if (!value.empty()) answer.emplace_back(value);
    }
    if (pclose(reader) != 0) answer.clear();
    return answer;
}

struct Row {
    std::string name;
    std::string repository;
    bool installed;
};

class PackageWindow {
    Fl_Text_Buffer log_;
    Fl_Double_Window window_{900, 650, "ReliefPackages"};
    Fl_Input *filter_;
    Fl_Hold_Browser *list_;
    Fl_Text_Display *display_;
    Fl_Box *status_;
    Fl_Button *installed_, *search_, *add_, *remove_, *upgrade_;
    std::vector<Row> rows_;
    bool show_installed_ = true;
    relief::Process transaction_;

    /** @brief Add a bounded set of matching packages and report their installed state. */
    void add_database(alpm_db_t *database, alpm_db_t *local, const std::string &filter)
    {
        for (const alpm_list_t *entry = alpm_db_get_pkgcache(database); entry && rows_.size() < ResultLimit;
             entry = entry->next) {
            auto *package = static_cast<alpm_pkg_t *>(entry->data);
            std::string name = alpm_pkg_get_name(package);
            if (name.find(filter) == std::string::npos) continue;
            const bool present = database == local || alpm_db_get_pkg(local, name.c_str());
            std::string line = name + "\t" + alpm_pkg_get_version(package) + "\t" + alpm_db_get_name(database);
            if (present && database != local) line += std::string("\t") + T("Installed");
            list_->add(line.c_str());
            rows_.push_back({name, alpm_db_get_name(database), present});
        }
    }

    /** @brief Read local and cached sync databases through libalpm as the desktop user. */
    void load(bool installed)
    {
        show_installed_ = installed;
        list_->clear();
        rows_.clear();
        const auto paths = pacman_config("/usr/bin/pacman-conf DBPath");
        const auto repositories = pacman_config("/usr/bin/pacman-conf --repo-list");
        alpm_errno_t error;
        alpm_handle_t *handle = paths.size() == 1 ? alpm_initialize("/", paths[0].c_str(), &error) : nullptr;
        if (!handle) {
            status_->label(T("Could not open the pacman database"));
            select();
            return;
        }
        std::string filter = filter_->value();
        alpm_db_t *local = alpm_get_localdb(handle);
        if (installed) add_database(local, local, filter);
        else {
            for (const auto &repository : repositories) {
                alpm_db_t *database = alpm_register_syncdb(handle, repository.c_str(), ALPM_SIG_USE_DEFAULT);
                if (database) add_database(database, local, filter);
            }
        }
        alpm_release(handle);
        status_->label(rows_.empty() ? T("No matching packages") :
                       rows_.size() == ResultLimit ? T("Showing the first 250 packages") :
                       installed ? T("Installed packages") : T("Cached repository packages"));
        select();
    }

    /** @brief Enable only the operations supported by the selected row and current transaction. */
    void select()
    {
        const int index = list_->value() - 1;
        const bool selected = index >= 0 && static_cast<size_t>(index) < rows_.size();
        if (selected && !show_installed_ && !transaction_.running()) add_->activate();
        else add_->deactivate();
        if (selected && rows_[index].installed && !transaction_.running()) remove_->activate();
        else remove_->deactivate();
    }

    /** @brief Append job output while retaining a readable bound on on-screen history. */
    void append(const char *data, size_t length)
    {
        if (!length) return;
        std::string text(data, length);
        for (char &character : text)
            if (character == '\r' || character == '\0') character = '\n';
        log_.append(text.c_str());
        if (log_.length() > LogLimit) log_.remove(0, log_.length() - LogLimit);
        display_->insert_position(log_.length());
        display_->show_insert_position();
    }

    /** @brief Stream libalpm transaction messages and distinguish failures from hook warnings. */
    static void pump(void *data)
    {
        auto &self = *static_cast<PackageWindow *>(data);
        auto &job = self.transaction_;
        job.step();
        const size_t output = job.output_size(), errors = job.errors_size();
        self.append(job.output(), output);
        self.append(job.errors(), errors);
        job.consume_output(output);
        job.consume_errors(errors);
        if (job.running()) {
            Fl::repeat_timeout(.1, pump, data);
            return;
        }
        const int result = job.exit_code();
        self.load(self.show_installed_);
        self.upgrade_->activate();
        self.status_->label(result == 0 ? T("Transaction completed") :
            result == 20 ? T("Packages changed. Review the hook error in the transaction log.") :
            result == 21 ? T("Transaction completed. Review the new configuration files in the log.") :
            result == 126 ? T("Authorization canceled") : T("Transaction failed. Review the log."));
    }

    /** @brief Request the dedicated polkit action for a single transaction. */
    void run(const char *operation, const std::string &target, const char *prompt)
    {
        if (transaction_.running()) return;
        if (fl_choice("%s", T("Cancel"), T("Continue"), nullptr, prompt) != 1) return;
        const char *const argv[] = {"/usr/bin/pkexec", "--disable-internal-agent",
            "/usr/libexec/reliefos/package-transaction", operation,
            target.empty() ? nullptr : target.c_str(), nullptr};
        log_.text("");
        if (!transaction_.start(argv, false)) {
            status_->label(T("Could not start authorization"));
            return;
        }
        upgrade_->deactivate();
        select();
        status_->label(T("Package transaction in progress"));
        Fl::add_timeout(.1, pump, this);
    }

public:
    /** @brief Construct the package browser and its transaction log. */
    PackageWindow()
    {
        filter_ = new Fl_Input(92, 14, 408, 34, T("Package"));
        installed_ = new Fl_Button(510, 14, 158, 34, T("Installed"));
        search_ = new Fl_Button(678, 14, 208, 34, T("Search repositories"));
        list_ = new Fl_Hold_Browser(14, 60, 872, 302);
        list_->format_char('\0');
        static const int columns[] = {380, 176, 110, 0};
        list_->column_widths(columns);
        add_ = new Fl_Button(14, 375, 126, 34, T("Install"));
        remove_ = new Fl_Button(150, 375, 126, 34, T("Remove"));
        upgrade_ = new Fl_Button(286, 375, 206, 34, T("Sync and upgrade system"));
        status_ = new Fl_Box(14, 418, 872, 26);
        status_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        display_ = new Fl_Text_Display(14, 450, 872, 186);
        display_->buffer(log_);
        window_.end();
        reliefos_fltk::style(&window_);
        window_.resizable(list_);
        window_.size_range(760, 550);
        installed_->callback([](Fl_Widget *, void *data) { static_cast<PackageWindow *>(data)->load(true); }, this);
        search_->callback([](Fl_Widget *, void *data) { static_cast<PackageWindow *>(data)->load(false); }, this);
        filter_->when(FL_WHEN_ENTER_KEY_ALWAYS);
        filter_->callback([](Fl_Widget *, void *data) {
            auto &self = *static_cast<PackageWindow *>(data);
            self.load(self.show_installed_);
        }, this);
        list_->callback([](Fl_Widget *, void *data) { static_cast<PackageWindow *>(data)->select(); }, this);
        auto change = [](Fl_Widget *button, void *data) {
            auto &self = *static_cast<PackageWindow *>(data);
            if (!self.list_->value()) return;
            const Row &row = self.rows_[self.list_->value() - 1];
            const bool install = button == self.add_;
            std::string prompt = std::string(install ? T("Install package") : T("Remove package")) + " " + row.name + "?";
            self.run(install ? "install" : "remove",
                install ? row.repository + "/" + row.name : row.name, prompt.c_str());
        };
        add_->callback(change, this);
        remove_->callback(change, this);
        upgrade_->callback([](Fl_Widget *, void *data) {
            static_cast<PackageWindow *>(data)->upgrade();
        }, this);
        window_.callback([](Fl_Widget *widget, void *data) {
            if (!static_cast<PackageWindow *>(data)->transaction_.running()) widget->hide();
        }, this);
    }

    /** @brief Open the package manager as the logged-in desktop user. */
    void show() { load(true); window_.show(); }
    void upgrade() {
        run("upgrade", "", T("Synchronize repositories and apply a full system upgrade?"));
    }
    void repair_ca() {
        run("repair-ca", "", T("Reinstall the official system certificate packages?"));
    }
};
}

int main(int argc, char **argv)
{
    const bool upgrade = argc == 2 && !std::strcmp(argv[1], "--upgrade");
    const bool repair_ca = argc == 2 && !std::strcmp(argv[1], "--repair-ca");
    if (argc != 1 && !upgrade && !repair_ca) return 2;
    reliefos_fltk::init("reliefpackages");
    PackageWindow window;
    window.show();
    if (upgrade) Fl::add_timeout(0, [](void *data) { static_cast<PackageWindow *>(data)->upgrade(); }, &window);
    if (repair_ca) Fl::add_timeout(0, [](void *data) { static_cast<PackageWindow *>(data)->repair_ca(); }, &window);
    return Fl::run();
}
