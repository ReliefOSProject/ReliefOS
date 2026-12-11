#ifndef RELIEFOS_INSTALLER_TIMEZONE_CHOICE_H
#define RELIEFOS_INSTALLER_TIMEZONE_CHOICE_H

#include <algorithm>
#include <FL/Fl.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>

/** @brief An installer choice whose open list stays within the screen. */
class InstallerTimezoneChoice final : public Fl_Choice {
    class Popup final : public Fl_Double_Window {
        Fl_Hold_Browser list;
        int selected = -1;

        void apply()
        {
            if (!list.value()) return;
            selected = list.value() - 1;
            hide();
        }

        int handle(int event) override
        {
            if (event == FL_PUSH && !Fl::event_inside(0, 0, w(), h())) {
                hide();
                return 1;
            }
            if (event != FL_KEYDOWN && event != FL_SHORTCUT)
                return Fl_Double_Window::handle(event);

            int row = list.value();
            int page = std::max(1, list.h() / (list.textsize() + 4) - 1);
            switch (Fl::event_key()) {
            case FL_Up: --row; break;
            case FL_Down: ++row; break;
            case FL_Page_Up: row -= page; break;
            case FL_Page_Down: row += page; break;
            case FL_Home: row = 1; break;
            case FL_End: row = list.size(); break;
            case FL_Enter:
            case FL_KP_Enter:
            case ' ': apply(); return 1;
            case FL_Escape:
            case FL_Tab: hide(); return 1;
            default: return 1;
            }
            row = std::clamp(row, 1, list.size());
            list.value(row);
            if (!list.displayed(row)) list.middleline(row);
            return 1;
        }

    public:
        Popup(int x, int y, int width, int height, const Fl_Choice &choice)
            : Fl_Double_Window(x, y, width, height), list(0, 0, width, height)
        {
            set_override();
            set_menu_window();
            list.has_scrollbar(Fl_Browser_::VERTICAL);
            list.textfont(choice.textfont());
            list.textsize(choice.textsize());
            list.when(FL_WHEN_RELEASE_ALWAYS);
            list.callback([](Fl_Widget *, void *data) {
                static_cast<Popup *>(data)->apply();
            }, this);
            for (const Fl_Menu_Item *item = choice.menu(); item->label(); ++item)
                list.add(item->label());
            list.value(choice.value() + 1);
            list.middleline(list.value());
            end();
        }

        int choose()
        {
            show();
            Fl::flush();
            Fl::grab(this);
            while (shown() && Fl::wait()) {}
            if (Fl::grab() == this) Fl::grab(nullptr);
            return selected;
        }
    };

    int handle(int event) override
    {
        const bool click = event == FL_PUSH;
        const bool keyboard = event == FL_KEYDOWN &&
            (Fl::event_key() == ' ' || Fl::event_key() == FL_Down) &&
            !(Fl::event_state() & (FL_SHIFT | FL_CTRL | FL_ALT | FL_META));
        if (!click && !keyboard) return Fl_Choice::handle(event);
        if (!menu() || size() < 2) return 0;

        // Use the event's client origin so window decorations cannot offset the popup.
        int x = this->x() + Fl::event_x_root() - Fl::event_x();
        int y = this->y() + Fl::event_y_root() - Fl::event_y();
        if (Fl::visible_focus()) take_focus();
        int sx, sy, sw, sh;
        Fl::screen_work_area(sx, sy, sw, sh, x, y);
        int wanted = std::min(12, size() - 1) * (textsize() + 6) + 4;
        int top = std::clamp(y, sy, sy + sh);
        int bottom = std::clamp(y + h(), sy, sy + sh);
        int below = sy + sh - bottom;
        int above = top - sy;
        bool opens_below = below >= wanted || below >= above;
        int height = std::max(1, std::min(wanted, opens_below ? below : above));
        int width = std::min(w(), sw);
        // A positioned FLTK window joins the current group unless it is cleared.
        Fl_Group::current(nullptr);
        Popup popup(std::clamp(x, sx, sx + sw - width),
                    opens_below ? bottom : top - height, width, height, *this);
        Fl_Widget_Tracker tracker(this);
        int index = popup.choose();
        if (!tracker.deleted() && index >= 0) {
            picked(menu() + index);
            if (!tracker.deleted()) redraw();
        }
        return 1;
    }

public:
    using Fl_Choice::Fl_Choice;
};

#endif
