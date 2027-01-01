// SPDX-License-Identifier: Apache-2.0
#include "../fltk_support.h"
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Tabs.H>
#include <algorithm>
#include <cstdlib>
#include <array>
#include <cstdio>

namespace {

constexpr Fl_Color ink = 0x17284000u;
constexpr Fl_Color blue = 0x1e59b500u;
constexpr Fl_Color pale = 0xebf3ff00u;
constexpr Fl_Color muted = 0x51657c00u;

Fl_Box *text(int x, int y, int w, int h, const char *label, int size = 15)
{
    auto *box = new Fl_Box(x, y, w, h, label);
    box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    box->labelsize(size);
    box->labelcolor(ink);
    return box;
}

class ClickTarget : public Fl_Button {
    Fl_Box &feedback_;
public:
    ClickTarget(Fl_Box &feedback) : Fl_Button(50, 182, 496, 94, T("Try clicking here")),
                                   feedback_(feedback)
    {
        color(pale);
        labelcolor(blue);
        callback([](Fl_Widget *, void *data) {
            auto &target = *static_cast<ClickTarget *>(data);
            target.feedback_.copy_label(T("Single click received."));
        }, this);
    }

    int handle(int event) override
    {
        if (event == FL_PUSH && Fl::event_button() == FL_RIGHT_MOUSE) {
            Fl_Menu_Item menu[2]{};
            menu[0].label(T("Try this menu item"));
            if (menu->popup(Fl::event_x(), Fl::event_y()))
                feedback_.copy_label(T("You opened the context menu and selected an item."));
            return 1;
        }
        if (event == FL_RELEASE && Fl::event_inside(this) && Fl::event_button() == FL_LEFT_MOUSE &&
            Fl::event_is_click() && Fl::event_clicks()) {
            const int handled = Fl_Button::handle(event);
            feedback_.copy_label(T("Double-click received."));
            Fl::event_clicks(0);
            return handled;
        }
        return Fl_Button::handle(event);
    }
};

class MotionTarget : public Fl_Box {
    static constexpr int tile_size = 52;
    Fl_Box &feedback_;
    int tile_x_ = 18, tile_y_ = 54, offset_x_ = 0, offset_y_ = 0, page_ = 0;
    bool dragging_ = false;
public:
    MotionTarget(Fl_Box &feedback) : Fl_Box(50, 167, 496, 126), feedback_(feedback) {}

    void draw() override
    {
        fl_push_clip(x(), y(), w(), h());
        fl_color(pale);
        fl_rectf(x(), y(), w(), h());
        fl_color(muted);
        fl_font(FL_HELVETICA, 14);
        char page[80];
        std::snprintf(page, sizeof(page), T("Scroll position %d of %d"), page_ + 1, 5);
        fl_draw(page, x() + 18, y() + 28);
        fl_color(FL_WHITE);
        fl_rectf(x() + w() - 76, y() + 54, tile_size, tile_size);
        fl_color(blue);
        fl_line_style(FL_DASH);
        fl_rect(x() + w() - 76, y() + 54, tile_size, tile_size);
        fl_line_style(0);
        fl_rectf(x() + tile_x_, y() + tile_y_, tile_size, tile_size);
        fl_color(FL_WHITE);
        fl_draw(T("Drag"), x() + tile_x_, y() + tile_y_, tile_size, tile_size, FL_ALIGN_CENTER);
        fl_pop_clip();
    }

    int handle(int event) override
    {
        const int px = Fl::event_x() - x(), py = Fl::event_y() - y();
        switch (event) {
        case FL_MOUSEWHEEL:
            if (!Fl::event_inside(this) || !Fl::event_dy()) return 0;
            page_ = std::clamp(page_ + Fl::event_dy(), 0, 4);
            feedback_.copy_label(T("The wheel moves content up or down."));
            redraw();
            return 1;
        case FL_PUSH:
            if (Fl::event_button() != FL_LEFT_MOUSE || px < tile_x_ || py < tile_y_ ||
                px >= tile_x_ + tile_size || py >= tile_y_ + tile_size)
                return 0;
            offset_x_ = px - tile_x_;
            offset_y_ = py - tile_y_;
            dragging_ = true;
            return 1;
        case FL_DRAG:
            if (!dragging_) return 0;
            tile_x_ = std::clamp(px - offset_x_, 0, w() - tile_size);
            tile_y_ = std::clamp(py - offset_y_, 40, h() - tile_size);
            redraw();
            return 1;
        case FL_RELEASE:
            if (!dragging_) return 0;
            dragging_ = false;
            if (std::abs(tile_x_ - (w() - 76)) <= 16 && std::abs(tile_y_ - 54) <= 16) {
                tile_x_ = w() - 76;
                tile_y_ = 54;
                feedback_.copy_label(T("You dropped the tile on its target."));
            } else {
                feedback_.copy_label(T("The tile moved. Try dropping it on the outlined square."));
            }
            redraw();
            return 1;
        default:
            return Fl_Box::handle(event);
        }
    }
};

class Tutorial {
    Fl_Double_Window window_{596, 445, T("Getting started with ReliefOS")};
    Fl_Box *step_ = nullptr;
    Fl_Button *back_ = nullptr, *next_ = nullptr;
    std::array<Fl_Group *, 3> pages_{};
    unsigned page_ = 0;

    Fl_Group *begin_page(unsigned index, const char *heading, const char *instructions)
    {
        auto *group = new Fl_Group(27, 58, 542, 314);
        pages_[index] = group;
        group->box(FL_BORDER_BOX);
        group->color(FL_WHITE);
        text(50, 73, 496, 38, heading, 23)->labelfont(FL_HELVETICA_BOLD);
        text(50, 112, 496, 50, instructions);
        return group;
    }

    void show_page(unsigned index)
    {
        pages_[page_]->hide();
        page_ = index;
        pages_[page_]->show();
        char description[76];
        std::snprintf(description, sizeof(description), T("Step %u of %u"),
                      page_ + 1, static_cast<unsigned>(pages_.size()));
        step_->copy_label(description);
        if (page_) back_->activate(); else back_->deactivate();
        next_->copy_label(page_ + 1 == pages_.size() ? T("Finish") : T("Next"));
        next_->take_focus();
        window_.redraw();
    }

public:
    Tutorial()
    {
        window_.color(fl_rgb_color(247, 250, 255));
        window_.set_modal();
        step_ = text(28, 17, 540, 31, "", 15);
        step_->labelcolor(blue);
        step_->labelfont(FL_HELVETICA_BOLD);

        auto *page = begin_page(0, T("Click and open menus"),
            T("Click once to select. Click twice quickly to open. Right-click to see actions for the item."));
        auto *feedback = text(50, 302, 496, 48, T("Use the practice button to try all three gestures."));
        feedback->labelcolor(muted);
        new ClickTarget(*feedback);
        page->end();

        page = begin_page(1, T("Scroll and drag"),
            T("Scroll over the practice area. Hold the left mouse button to move the blue tile onto the outlined square."));
        feedback = text(50, 302, 496, 48, T("You can also scroll with two fingers on a touchpad."));
        feedback->labelcolor(muted);
        new MotionTarget(*feedback);
        page->end();

        page = begin_page(2, T("Use window controls"),
            T("Tabs switch sections, checkboxes toggle options, and a drop-down lets you choose one value."));
        auto *tabs = new Fl_Tabs(50, 172, 496, 125);
        auto *options = new Fl_Group(50, 202, 496, 95, T("Options"));
        auto *choice = new Fl_Choice(192, 218, 270, 30, T("Text size"));
        choice->add(T("Small"));
        choice->add(T("Medium"));
        choice->add(T("Large"));
        choice->value(1);
        auto *toggle = new Fl_Check_Button(191, 255, 300, 29, T("Show example tips"));
        options->end();
        auto *preview = new Fl_Group(50, 202, 496, 95, T("Preview"));
        auto *example = text(66, 212, 464, 70, "");
        preview->end();
        tabs->end();
        tabs->value(options);
        tabs->when(FL_WHEN_CHANGED);
        preview_ = {tabs, preview, choice, toggle, example};
        tabs->callback([](Fl_Widget *, void *data) {
            auto &state = *static_cast<PreviewState *>(data);
            if (state.tabs->value() != state.page) return;
            constexpr int sizes[] = {13, 16, 20};
            state.text->labelsize(sizes[std::clamp(state.choice->value(), 0, 2)]);
            state.text->copy_label(state.tips->value() ? T("Tip: Tab moves to the next control. Space toggles a checkbox.")
                                                      : T("This text uses the selected size."));
            state.text->redraw();
        }, &preview_);
        text(50, 302, 496, 48, T("Change the options, then open Preview to see the result."))->labelcolor(muted);
        page->end();

        auto *close = new Fl_Button(28, 392, 106, 34, T("Close"));
        close->callback([](Fl_Widget *, void *data) { static_cast<Tutorial *>(data)->window_.hide(); }, this);
        back_ = new Fl_Button(331, 392, 108, 34, T("Back"));
        back_->callback([](Fl_Widget *, void *data) {
            auto &tutorial = *static_cast<Tutorial *>(data);
            if (tutorial.page_) tutorial.show_page(tutorial.page_ - 1);
        }, this);
        next_ = new Fl_Button(451, 392, 117, 34, T("Next"));
        next_->callback([](Fl_Widget *, void *data) {
            auto &tutorial = *static_cast<Tutorial *>(data);
            if (tutorial.page_ + 1 == tutorial.pages_.size()) tutorial.window_.hide();
            else tutorial.show_page(tutorial.page_ + 1);
        }, this);
        window_.end();
        reliefos_fltk::style(&window_);
        for (auto *group : pages_) group->hide();
        show_page(0);
    }

    void run()
    {
        window_.show();
        while (window_.shown()) Fl::wait();
    }

private:
    struct PreviewState {
        Fl_Tabs *tabs;
        Fl_Group *page;
        Fl_Choice *choice;
        Fl_Check_Button *tips;
        Fl_Box *text;
    } preview_{};
};
}

void show_tutorial(Fl_Widget *, void *)
{
    Tutorial tutorial;
    tutorial.run();
}
