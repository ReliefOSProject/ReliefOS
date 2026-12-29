#ifndef RELIEFOS_INSTALLER_TIMEZONE_CHOICE_H
#define RELIEFOS_INSTALLER_TIMEZONE_CHOICE_H

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>

/** @brief An installer choice whose open list stays within the screen. */
class InstallerTimezoneChoice final : public Fl_Choice {
    static constexpr int search_height = 44;

    class Popup final : public Fl_Double_Window {
        const Fl_Choice &choice_;
        Fl_Box search_label;
        Fl_Input search;
        Fl_Hold_Browser list;
        Fl_Box empty;
        std::vector<int> visible;
        int selected = -1;

        static std::string searchable(std::string text)
        {
            for (char &ch : text) {
                if (ch == '_') ch = ' ';
                if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
            }
            return text;
        }

        void filter()
        {
            std::istringstream query(searchable(search.value()));
            std::vector<std::string> terms;
            for (std::string term; query >> term;) terms.push_back(term);
            list.clear();
            visible.clear();
            for (int i = 0; i < choice_.size() - 1; ++i) {
                const char *label = choice_.menu()[i].label();
                const std::string haystack = searchable(label);
                if (std::any_of(terms.begin(), terms.end(), [&](const std::string &term) {
                    return haystack.find(term) == std::string::npos;
                })) continue;
                visible.push_back(i);
                list.add(label);
                if (i == choice_.value() && terms.empty()) list.value(list.size());
            }
            if (visible.empty()) {
                list.hide();
                empty.show();
            } else {
                empty.hide();
                list.show();
                if (!list.value()) list.value(1);
                list.middleline(list.value());
            }
        }

        void apply()
        {
            int row = list.value();
            if (row < 1 || static_cast<size_t>(row) > visible.size()) return;
            selected = visible[row - 1];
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
            case FL_Enter:
            case FL_KP_Enter: apply(); return 1;
            case FL_Escape:
            case FL_Tab: hide(); return 1;
            default:
                // A grabbed menu receives keyboard events before any child.
                return search.handle(event);
            }
            if (!list.size()) return 1;
            row = std::clamp(row, 1, list.size());
            list.value(row);
            if (!list.displayed(row)) list.middleline(row);
            return 1;
        }

    public:
        Popup(int x, int y, int width, int height, const Fl_Choice &choice)
            : Fl_Double_Window(x, y, width, height), choice_(choice),
              search_label(8, 7, 85, 30, T("Search")),
              search(93, 7, width - 101, 30),
              list(0, search_height, width, height - search_height),
              empty(0, search_height, width, height - search_height,
                    T("No matching time zones"))
        {
            set_override();
            set_menu_window();
            search_label.align(FL_ALIGN_INSIDE | FL_ALIGN_LEFT);
            search.maximum_size(128);
            search.when(FL_WHEN_CHANGED);
            search.callback([](Fl_Widget *, void *data) {
                static_cast<Popup *>(data)->filter();
            }, this);
            list.has_scrollbar(Fl_Browser_::VERTICAL);
            list.format_char(0);
            list.textfont(choice.textfont());
            list.textsize(choice.textsize());
            empty.box(FL_FLAT_BOX);
            empty.color(FL_BACKGROUND2_COLOR);
            list.when(FL_WHEN_RELEASE_ALWAYS);
            list.callback([](Fl_Widget *, void *data) {
                auto *popup = static_cast<Popup *>(data);
                if (Fl::event_button() == FL_LEFT_MOUSE) popup->apply();
            }, this);
            filter();
            end();
        }

        int choose()
        {
            show();
            Fl::flush();
            Fl::grab(this);
            search.take_focus();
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
        int wanted = search_height + std::min(12, size() - 1) * (textsize() + 6) + 4;
        int top = std::clamp(y, sy, sy + sh);
        int bottom = std::clamp(y + h(), sy, sy + sh);
        int below = sy + sh - bottom;
        int above = top - sy;
        bool opens_below = below >= wanted || below >= above;
        int height = std::min(wanted, opens_below ? below : above);
        int width = std::min(w(), sw);
        if (height <= search_height || width <= 101) return 1;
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
