// SPDX-License-Identifier: Apache-2.0
#ifndef RELIEFOS_STARTUP_SPLASH_H
#define RELIEFOS_STARTUP_SPLASH_H

#include "../fltk_support.h"
#include <FL/Fl_Box.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_PNG_Image.H>
#include <string>

namespace reliefos_fltk {

class StartupSplash {
    static constexpr int width = 390, height = 166;
    Fl_PNG_Image icon_;
    Fl_Double_Window window_{width, height};
    Fl_Box icon_box_{22, 28, 96, 96};
    Fl_Box title_{134, 40, 236, 46};
    Fl_Box activity_{134, 86, 236, 30};
    Fl_Box stripe_{0, height - 4, width, 4};
public:
    StartupSplash(const char *app, const char *name, Fl_Color accent)
        : icon_((std::string("/usr/share/icons/hicolor/128x128/apps/reliefos-") +
                 app + ".png").c_str())
    {
        window_.end();
        window_.border(0);
        window_.set_override();
        window_.color(fl_rgb_color(248, 250, 254));
        if (!icon_.fail()) {
            icon_.scale(96, 96, 1, 1);
            icon_box_.image(&icon_);
        }
        title_.label(name);
        title_.labelsize(27);
        title_.labelfont(FL_HELVETICA_BOLD);
        title_.labelcolor(fl_rgb_color(22, 40, 65));
        title_.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        activity_.label(T("Starting application…"));
        activity_.labelsize(15);
        activity_.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        if (icon_.fail()) {
            title_.resize(16, 40, width - 32, 46);
            activity_.resize(16, 86, width - 32, 30);
            title_.align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
            activity_.align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
        }
        stripe_.box(FL_FLAT_BOX);
        stripe_.color(accent);
        int x, y, w, h, pointer_x, pointer_y;
        Fl::get_mouse(pointer_x, pointer_y);
        Fl::screen_work_area(x, y, w, h, Fl::screen_num(pointer_x, pointer_y));
        window_.position(x + (w - width) / 2, y + (h - height) / 2);
        window_.callback([](Fl_Widget *, void *) {});
        window_.show();
        // Process the initial expose before synchronous application setup.
        window_.wait_for_expose();
        Fl::flush();
    }

    void finish() { window_.hide(); }
};
}
#endif
