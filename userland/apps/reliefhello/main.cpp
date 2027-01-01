/* SPDX-License-Identifier: Apache-2.0 */
#include "../fltk_support.h"
#include "../shared/project_info.h"
#include "../taskmgr/autostart.h"
#include <FL/Fl_Box.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_PNG_Image.H>
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

int preview_fireworks();
int watch_new_year();
void show_tutorial(Fl_Widget *, void *);

namespace {
constexpr char startup_id[] = "reliefhello.desktop";
constexpr char website[] = "https://reliefosproject.github.io/ReliefOS/";
constexpr char repository[] = "https://github.com/ReliefOSProject/ReliefOS";

const autostart::Entry *startup_entry(autostart::Paths &paths, autostart::Snapshot &snapshot,
                                      relief::Text &error)
{
    if (!paths.initialize(error)) return nullptr;
    if (!autostart::scan(paths, snapshot)) {
        error = snapshot.error;
        return nullptr;
    }
    for (const auto &entry : snapshot.entries)
        if (entry.id == startup_id) return &entry;
    error.set(T("The startup entry is unavailable."));
    return nullptr;
}

void open_link(Fl_Widget *, void *url)
{
    GError *error = nullptr;
    if (!g_app_info_launch_default_for_uri(static_cast<const char *>(url), nullptr, &error)) {
        fl_alert("%s", T("Could not open the link in your default browser."));
        if (error) {
            fprintf(stderr, "[reliefhello] browser: %s\n", error->message);
            g_error_free(error);
        }
    }
}

void toggle_startup(Fl_Widget *widget, void *)
{
    auto &button = *static_cast<Fl_Check_Button *>(widget);
    autostart::Paths paths;
    autostart::Snapshot snapshot;
    relief::Text error, selected;
    const auto *entry = startup_entry(paths, snapshot, error);
    if (entry) {
        autostart::Request request;
        request.action = autostart::Action::Toggle;
        request.original = *entry;
        request.edit.enabled = button.value() != 0;
        if (autostart::change(paths, request, selected, error)) return;
    }
    fl_alert("%s\n%s", T("Could not save the startup preference."), T(error.c_str()));
    auto *current = startup_entry(paths, snapshot, error);
    if (current) button.value(!current->hidden);
    else button.deactivate();
}

int welcome(bool at_login)
{
    autostart::Paths paths;
    autostart::Snapshot snapshot;
    relief::Text error;
    const auto *entry = startup_entry(paths, snapshot, error);
    if (at_login && (!entry || entry->hidden || entry->state != autostart::State::Ready)) return 0;

    constexpr Fl_Color ink = 0x17284000u, blue = 0x1e59b500u;
    Fl_PNG_Image logo("/usr/share/icons/hicolor/128x128/apps/reliefos-reliefhello.png");
    Fl_Double_Window window(480, 424, "ReliefOS Hello");
    window.xclass("reliefos-reliefhello");
    window.color(fl_rgb_color(247, 250, 255));
    Fl_Box emblem(176, 16, 128, 128);
    if (!logo.fail()) emblem.image(&logo);

    Fl_Box greeting(24, 153, 432, 51, T("Welcome to ReliefOS!"));
    greeting.labelfont(FL_HELVETICA_BOLD);
    greeting.labelsize(28);
    greeting.labelcolor(ink);
    greeting.align(FL_ALIGN_INSIDE | FL_ALIGN_CENTER | FL_ALIGN_WRAP);

    Fl_Button site(35, 222, 195, 40, T("Official website"));
    site.labelcolor(blue);
    site.tooltip(website);
    site.callback(open_link, const_cast<char *>(website));
    Fl_Button source(250, 222, 195, 40, T("Source repository"));
    source.labelcolor(blue);
    source.tooltip(repository);
    source.callback(open_link, const_cast<char *>(repository));

    Fl_Button tutorial(35, 276, 410, 38, T("Interactive desktop tutorial"));
    tutorial.labelcolor(blue);
    tutorial.callback(show_tutorial);

    Fl_Check_Button startup(34, 332, 278, 27, T("Show at sign-in"));
    startup.value(entry && !entry->hidden);
    if (!entry) startup.deactivate();
    else startup.callback(toggle_startup);
    static char license[] = "/usr/share/licenses/reliefos-hello/LICENSE";
    Fl_Button project(35, 370, 210, 35, T("License and contributors"));
    project.callback(show_project_info, license);
    Fl_Button close(347, 370, 98, 35, T("Close"));
    close.callback([](Fl_Widget *, void *data) { static_cast<Fl_Window *>(data)->hide(); }, &window);
    window.end();
    reliefos_fltk::style(&window);
    window.show();
    return Fl::run();
}
} // namespace

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--new-year")) return watch_new_year();
    if (argc == 2 && !strcmp(argv[1], "--preview-fireworks")) return preview_fireworks();
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--autostart"))) return 2;
    if (!getenv("DISPLAY") || !*getenv("DISPLAY")) return 0;
    reliefos_fltk::init("reliefhello");
    return welcome(argc == 2);
}
