#include "installer_log_view.h"
#include <FL/Fl_Box.H>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>

static void pump(double seconds)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds((int)(seconds * 1000));
    while (std::chrono::steady_clock::now() < end) Fl::wait(0.01);
}

static std::string text(Fl_Text_Display *display)
{
    char *value = display->buffer()->text();
    std::string result(value);
    free(value);
    return result;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "w"); assert(file);
    fputs("first transaction\n", file); fclose(file);
    Fl::scheme("gtk+");
    Fl_Window installer(768, 540, "Installer remains active");
    Fl_Box active(20, 20, 400, 40, "Configuration and progress stay available");
    installer.end(); installer.show();
    InstallerLogWindow view(argv[1]);
    view.show();
    assert(view.w() + 24 <= Fl::w() && view.h() + 64 <= Fl::h());
    auto *display = dynamic_cast<Fl_Text_Display *>(view.child(0));
    auto *follow = dynamic_cast<Fl_Check_Button *>(view.child(1));
    auto *refresh = dynamic_cast<Fl_Button *>(view.child(2));
    auto *close = dynamic_cast<Fl_Button *>(view.child(3));
    assert(display && follow && refresh && close);
    assert(!view.modal());
    pump(0.5);
    assert(text(display) == "first transaction\n");
    file = fopen(argv[1], "a"); assert(file);
    fputs("安装ログ: packages installed\n", file); fclose(file);
    pump(1.5);
    assert(text(display).find("packages installed") != std::string::npos);
    follow->value(0);
    pump(0.3);
    std::string paused = text(display);
    file = fopen(argv[1], "a"); assert(file);
    fputs("installation failed: test error\n", file); fclose(file);
    pump(1.2);
    assert(text(display) == paused);
    refresh->do_callback();
    pump(0.3);
    assert(text(display).find("test error") != std::string::npos);
    view.resize(view.x(), view.y(), 560, 300);
    pump(0.1);
    for (int i = 0; i < view.children(); ++i) {
        auto *child = view.child(i);
        assert(child->x() >= 0 && child->y() >= 0);
        assert(child->x() + child->w() <= view.w());
        assert(child->y() + child->h() <= view.h());
    }
    close->do_callback();
    pump(0.2);
    assert(!view.shown() && installer.shown());
    view.show(); pump(0.3);
    assert(view.shown() && text(display).find("test error") != std::string::npos);
    view.hide(); pump(0.2); installer.hide();
    puts("PASS GUI log: live refresh, pause, manual refresh, resize, close and reopen");
}
