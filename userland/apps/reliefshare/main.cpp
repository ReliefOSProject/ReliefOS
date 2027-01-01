// SPDX-License-Identifier: Apache-2.0
#include "server.h"
#include "../fltk_support.h"
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Table_Row.H>
#include <qrencode.h>
#include <reliefos/xdg.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <thread>

namespace {
const Fl_Color Accent = fl_rgb_color(34, 107, 209);

std::string size_text(uint64_t bytes)
{
    static const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double value = static_cast<double>(bytes);
    unsigned unit = 0;
    while (value >= 1024 && unit < 4) {
        value /= 1024;
        ++unit;
    }
    char result[64];
    std::snprintf(result, sizeof(result), value < 10 && unit ? "%.1f %s" : "%.0f %s",
                  value, units[unit]);
    return result;
}

const char *status_text(reliefshare::TransferStatus state)
{
    switch (state) {
    case reliefshare::TransferStatus::Active: return T("Transferring");
    case reliefshare::TransferStatus::Finishing: return T("Saving");
    case reliefshare::TransferStatus::Complete: return T("Complete");
    case reliefshare::TransferStatus::Cancelled: return T("Cancelled");
    case reliefshare::TransferStatus::Failed: return T("Failed");
    }
    return T("Failed");
}

class QrBox : public Fl_Box {
    QRcode *code_ = nullptr;
public:
    QrBox(int x, int y, int w, int h) : Fl_Box(x, y, w, h) {
        box(FL_BORDER_BOX);
        color(FL_WHITE);
    }
    ~QrBox() override { if (code_) QRcode_free(code_); }
    void link(const std::string &link) {
        if (code_) QRcode_free(code_);
        code_ = link.empty() ? nullptr : QRcode_encodeString8bit(link.c_str(), 0, QR_ECLEVEL_M);
        redraw();
    }
    void draw() override {
        Fl_Box::draw();
        if (!code_) {
            fl_color(fl_rgb_color(100, 112, 130));
            fl_font(FL_HELVETICA, 14);
            fl_draw(T("Start sharing to display\na QR code."), x() + 20, y() + 20,
                    w() - 40, h() - 40, FL_ALIGN_CENTER | FL_ALIGN_WRAP);
            return;
        }
        int modules = code_->width + 8;
        int scale = std::max(1, (std::min(w(), h()) - 20) / modules);
        int left = x() + (w() - modules * scale) / 2 + 4 * scale;
        int top = y() + (h() - modules * scale) / 2 + 4 * scale;
        fl_color(FL_BLACK);
        for (int row = 0; row < code_->width; ++row)
            for (int column = 0; column < code_->width; ++column)
                if (code_->data[row * code_->width + column] & 1)
                    fl_rectf(left + column * scale, top + row * scale, scale, scale);
    }
};

class Transfers : public Fl_Table_Row {
public:
    std::vector<reliefshare::Transfer> entries;
    Transfers(int x, int y, int w, int h) : Fl_Table_Row(x, y, w, h) {
        cols(4);
        col_header(1);
        col_header_height(30);
        row_header(0);
        row_height_all(36);
        type(SELECT_SINGLE);
        color(FL_WHITE);
        selection_color(Accent);
        resize(x, y, w, h);
        end();
    }
    void resize(int x, int y, int w, int h) override {
        Fl_Table_Row::resize(x, y, w, h);
        col_width(0, std::max(160, w - 484));
        col_width(1, 94);
        col_width(2, 206);
        col_width(3, 160);
    }
    void draw_cell(TableContext context, int row, int column, int x, int y, int w, int h) override {
        if (context != CONTEXT_COL_HEADER && context != CONTEXT_CELL) return;
        bool header = context == CONTEXT_COL_HEADER;
        bool selected = !header && row_selected(row);
        fl_push_clip(x, y, w, h);
        fl_color(header ? fl_rgb_color(234, 239, 246) :
                 selected ? fl_rgb_color(223, 235, 251) : FL_WHITE);
        fl_rectf(x, y, w, h);
        std::string label;
        if (header) {
            const char *labels[] = {T("File"), T("Direction"), T("Progress"), T("Status")};
            label = labels[column];
        } else {
            const auto &entry = entries[static_cast<size_t>(row)];
            switch (column) {
            case 0: label = entry.name; break;
            case 1: label = entry.upload ? T("Receive") : T("Send"); break;
            case 2: {
                double fraction = entry.total ? static_cast<double>(entry.bytes) / entry.total :
                    entry.status == reliefshare::TransferStatus::Complete ? 1 : 0;
                fl_color(fl_rgb_color(235, 240, 248));
                fl_rectf(x + 7, y + 7, w - 14, h - 14);
                fl_color(fl_rgb_color(183, 211, 249));
                fl_rectf(x + 7, y + 7, static_cast<int>((w - 14) * std::min(1.0, fraction)), h - 14);
                label = size_text(entry.bytes) + " / " + size_text(entry.total);
                break;
            }
            case 3:
                label = status_text(entry.status);
                if (entry.error) label += " (" + std::to_string(entry.error) + ")";
                break;
            }
        }
        fl_color(fl_rgb_color(35, 49, 69));
        fl_font(header ? FL_HELVETICA_BOLD : FL_HELVETICA, 14);
        fl_draw(label.c_str(), x + 9, y, w - 18, h, FL_ALIGN_LEFT);
        fl_color(fl_rgb_color(225, 231, 239));
        fl_line(x, y + h - 1, x + w, y + h - 1);
        fl_pop_clip();
    }
};

class App {
    reliefshare::Server server_;
    std::vector<reliefshare::Address> addresses_;
    std::thread control_;
    std::atomic<bool> done_{false};
    bool busy_ = false, closing_ = false, success_ = false;
    std::string error_;
    Fl_Double_Window window_{900, 700, "ReliefShare"};
    Fl_Input *directory_;
    Fl_Choice *network_;
    Fl_Button *browse_, *refresh_, *toggle_, *copy_, *cancel_;
    Fl_Box *status_, *address_;
    QrBox *qr_;
    Transfers *table_;

    static void tick(void *data) {
        auto &app = *static_cast<App *>(data);
        app.update();
        if (app.window_.shown()) Fl::repeat_timeout(.25, tick, data);
    }
    void controls() {
        bool running = server_.running();
        toggle_->copy_label(busy_ ? T("Please wait...") : running ? T("Stop sharing") : T("Start sharing"));
        if (busy_ || (!running && addresses_.empty())) toggle_->deactivate(); else toggle_->activate();
        if (busy_ || running) {
            directory_->deactivate();
            browse_->deactivate();
            network_->deactivate();
            refresh_->deactivate();
        } else {
            directory_->activate();
            browse_->activate();
            if (addresses_.empty()) network_->deactivate(); else network_->activate();
            refresh_->activate();
        }
        if (running && !busy_) copy_->activate(); else copy_->deactivate();
    }
    void refresh_networks() {
        const int previous = network_->value();
        auto available = reliefshare::addresses();
        int selected = available.empty() ? -1 : 0;
        network_->clear();
        for (size_t i = 0; i < available.size(); ++i) {
            const auto &entry = available[i];
            network_->add(" ");
            network_->replace(static_cast<int>(i), (entry.interface + "  " + entry.ip).c_str());
            if (previous >= 0 && static_cast<size_t>(previous) < addresses_.size() &&
                entry.interface == addresses_[previous].interface && entry.ip == addresses_[previous].ip)
                selected = static_cast<int>(i);
        }
        addresses_ = std::move(available);
        network_->value(selected);
        network_->redraw();
        status_->copy_label(addresses_.empty() ? T("No IPv4 network interfaces available") : T("Sharing is stopped"));
        controls();
    }
    void stop() {
        busy_ = true;
        done_.store(false);
        status_->copy_label(T("Stopping sharing..."));
        controls();
        control_ = std::thread([this] {
            server_.stop();
            success_ = true;
            done_.store(true);
        });
    }
    void toggle() {
        if (busy_) return;
        if (server_.running()) {
            stop();
            return;
        }
        int index = network_->value();
        if (index < 0 || static_cast<size_t>(index) >= addresses_.size()) return;
        reliefshare::Options options{directory_->value(), addresses_[index].ip, 0};
        busy_ = true;
        done_.store(false);
        error_.clear();
        status_->copy_label(T("Starting sharing..."));
        controls();
        control_ = std::thread([this, options] {
            success_ = server_.start(options, error_);
            done_.store(true);
        });
    }
    void close() {
        closing_ = true;
        if (busy_) return;
        if (server_.running()) stop(); else window_.hide();
    }
    void update() {
        if (busy_ && done_.load()) {
            control_.join();
            busy_ = false;
            if (closing_) {
                if (server_.running()) stop(); else window_.hide();
                return;
            }
            if (!success_) {
                status_->copy_label((std::string(T("Sharing could not start")) + "\n" + error_).c_str());
            } else if (server_.running()) {
                status_->copy_label(T("Sharing is active"));
                address_->copy_label(server_.address().c_str());
                qr_->link(server_.private_link());
            } else {
                status_->copy_label(T("Sharing is stopped"));
                address_->copy_label("");
                qr_->link("");
            }
            controls();
        }
        std::string selected;
        for (size_t i = 0; i < table_->entries.size(); ++i)
            if (table_->row_selected(static_cast<int>(i))) selected = table_->entries[i].id;
        table_->entries = server_.transfers();
        table_->rows(static_cast<int>(table_->entries.size()));
        bool cancellable = false;
        for (size_t i = 0; i < table_->entries.size(); ++i) {
            if (table_->entries[i].id == selected) {
                table_->select_row(static_cast<int>(i));
                cancellable = table_->entries[i].status == reliefshare::TransferStatus::Active;
            }
        }
        if (cancellable && !busy_) cancel_->activate(); else cancel_->deactivate();
        table_->redraw();
    }
public:
    App() {
        window_.begin();
        directory_ = new Fl_Input(20, 44, 660, 34, T("Shared folder"));
        directory_->align(FL_ALIGN_TOP_LEFT);
        char downloads[4096];
        struct stat info{};
        const char *home = std::getenv("HOME");
        if (!home || !*home) home = ".";
        std::string base = home;
        if (!reliefos_xdg_user_dir("DOWNLOAD", downloads, sizeof(downloads)) &&
            !stat(downloads, &info) && S_ISDIR(info.st_mode)) base = downloads;
        directory_->value((base + "/ReliefShare").c_str());
        browse_ = new Fl_Button(692, 44, 188, 34, T("Choose folder..."));
        browse_->callback([](Fl_Widget *, void *data) {
            auto &app = *static_cast<App *>(data);
            const char *path = fl_dir_chooser(T("Choose a shared folder"), app.directory_->value(), 0);
            if (path) app.directory_->value(path);
        }, this);
        network_ = new Fl_Choice(20, 110, 508, 34, T("Network interface"));
        network_->align(FL_ALIGN_TOP_LEFT);
        refresh_ = new Fl_Button(540, 110, 140, 34, T("Refresh networks"));
        refresh_->callback([](Fl_Widget *, void *data) { static_cast<App *>(data)->refresh_networks(); }, this);
        toggle_ = new Fl_Button(692, 110, 188, 34, T("Start sharing"));
        toggle_->callback([](Fl_Widget *, void *data) { static_cast<App *>(data)->toggle(); }, this);
        qr_ = new QrBox(20, 166, 266, 266);
        auto *instructions = new Fl_Box(316, 171, 558, 37, T("Scan with your phone"));
        instructions->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        instructions->labelfont(FL_HELVETICA_BOLD);
        instructions->labelsize(20);
        auto *hint = new Fl_Box(316, 214, 548, 64,
            T("Connect your phone to the same local network, then scan the QR code in its browser."));
        hint->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        status_ = new Fl_Box(316, 282, 548, 44, T("Sharing is stopped"));
        status_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        status_->labelcolor(Accent);
        copy_ = new Fl_Button(316, 340, 224, 38, T("Copy private link"));
        copy_->callback([](Fl_Widget *, void *data) {
            auto &app = *static_cast<App *>(data);
            auto link = app.server_.private_link();
            Fl::copy(link.c_str(), static_cast<int>(link.size()), 1);
            app.status_->copy_label(T("Private link copied"));
        }, this);
        auto *privacy = new Fl_Box(316, 389, 548, 52,
            T("Use a trusted network. Files are transferred over HTTP. A new private link is created each time sharing starts."));
        privacy->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        privacy->labelsize(13);
        privacy->labelcolor(fl_rgb_color(95, 109, 130));
        address_ = new Fl_Box(20, 438, 860, 27);
        address_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        address_->labelsize(13);
        table_ = new Transfers(20, 479, 860, 150);
        cancel_ = new Fl_Button(662, 649, 218, 32, T("Cancel selected transfer"));
        cancel_->callback([](Fl_Widget *, void *data) {
            auto &app = *static_cast<App *>(data);
            for (size_t i = 0; i < app.table_->entries.size(); ++i)
                if (app.table_->row_selected(static_cast<int>(i)))
                    app.server_.cancel(app.table_->entries[i].id);
        }, this);
        window_.end();
        window_.resizable(table_);
        window_.size_range(900, 700);
        window_.callback([](Fl_Widget *, void *data) { static_cast<App *>(data)->close(); }, this);
        reliefos_fltk::style(&window_);
        refresh_networks();
        cancel_->deactivate();
    }
    ~App() {
        Fl::remove_timeout(tick, this);
        if (control_.joinable()) control_.join();
    }
    int run() {
        window_.show();
        Fl::add_timeout(.25, tick, this);
        return Fl::run();
    }
};
}

int main()
{
    reliefos_fltk::init("reliefshare");
    App application;
    return application.run();
}
